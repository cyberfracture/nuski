// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/kit.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/rich_controls.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <source_location>
#include <span>
#include <stdexcept>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::ui;

void check(bool result, std::source_location at = std::source_location::current()) {
    if (!result) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
}

constexpr std::array variants{ButtonVariant::Primary, ButtonVariant::Tonal, ButtonVariant::Outline,
                              ButtonVariant::Ghost, ButtonVariant::AccentText, ButtonVariant::Danger};
constexpr std::array themes{Theme::System, Theme::Midnight, Theme::Graphite, Theme::Nord, Theme::SolarizedDark,
                            Theme::Daylight, Theme::Paper, Theme::Sage, Theme::Amber};
constexpr std::array sizes{ButtonSize::Regular, ButtonSize::Compact};

struct Scene {
    UiContext ctx;
    OverlayStack root;
    gfx::DrawList list;
    explicit Scene(const gfx::FontFace& face, EventLoop* loop = nullptr) : ctx(face, themeTokens(), loop) {}

    void frame(float width = 480, float height = 320, float scale = 1) {
        ctx.RenderFrame(root, list, width, height, scale);
    }
    void key(Key key, bool repeat = false) {
        KeyEvent event;
        event.key = key;
        event.pressed = true;
        event.repeat = repeat;
        check(ctx.dispatch(root, event));
    }
    void click(const Widget& target) {
        const auto b = target.bounds;
        const float x = b.x + b.width / 2, y = b.y + b.height / 2;
        for (bool down : {true, false})
            ctx.dispatch(root, PointerButtonEvent{x, y, MouseButton::Left, down});
    }
    bool act(const Widget& target, SemanticAction action) {
        auto snapshot = ctx.semanticSnapshot();
        SemanticActionRequest request;
        request.windowGeneration = snapshot->windowGeneration;
        request.expectedRevision = snapshot->revision;
        request.targetId = target.nodeId();
        request.action = action;
        return ctx.dispatchSemanticAction(root, request);
    }
};

bool glyph(const gfx::DrawPrim& p) {
    return p.kind == std::uint8_t(gfx::PrimKind::GlyphMask);
}
bool stroke(const gfx::DrawPrim& p) {
    return p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) && !p.fill_rgba && p.param_8_8;
}

// Inspect actual ink and gradient stops. Transparent controls can sit on any host surface.
void verifyContrast(std::span<const gfx::DrawPrim> prims, const ThemeTokens& t, Color ink) {
    if (glyph(prims.front()) || stroke(prims.front())) {
        for (auto surface : {t.window, t.surface, t.surfaceRaised})
            check(contrast(ink, surface) >= 4.5);
        return;
    }
    const auto base = Color::fromPremultipliedRgba8(prims.front().fill_rgba);
    if (base.a < 255) {
        for (auto surface : {t.window, t.surface, t.surfaceRaised})
            check(contrast(ink, blend(base, surface)) >= 4.5);
    } else {
        check(contrast(ink, base) >= 4.5);
    }
    if (prims[1].flags & gfx::VerticalGradient) {
        check(contrast(ink, Color::fromPremultipliedRgba8(prims[1].fill_rgba)) >= 4.5);
        check(contrast(ink, Color::fromPremultipliedRgba8(prims[1].aux_rgba)) >= 4.5);
    }
}

void verifyRestStyle(ButtonVariant variant, std::span<const gfx::DrawPrim> prims,
                     const ThemeTokens& t, Color ink) {
    const auto& base = prims.front();
    switch (variant) {
    case ButtonVariant::Primary:
        check(base.fill_rgba == t.accent.rgba8());
        check(ink == t.onAccent);
        break;
    case ButtonVariant::Tonal:
        check(base.fill_rgba == t.surfaceRaised.rgba8());
        check(ink == t.text);
        break;
    case ButtonVariant::Danger:
        check(base.fill_rgba == t.danger.rgba8());
        check(ink == t.onDanger);
        break;
    case ButtonVariant::Outline:
        check(stroke(base));
        check(base.aux_rgba == t.borderStrong.rgba8());
        break;
    case ButtonVariant::AccentText:
    case ButtonVariant::Ghost:
        check(glyph(base));
        check(ink == (variant == ButtonVariant::Ghost ? t.text : t.link));
        break;
    }
}

void verifyRing(std::span<const gfx::DrawPrim> prims, const ThemeTokens& t) {
    const auto ring = std::find_if(std::find_if(prims.begin(), prims.end(), glyph), prims.end(), stroke);
    check(ring != prims.end());
    const auto outer = Color::fromRgba8(ring->aux_rgba);
    for (auto surface : {t.window, t.surface, t.surfaceRaised, t.surfaceSunken, t.alternateBase})
        check(contrast(outer, surface) >= 3);
    if (ring + 1 != prims.end()) {
        check(stroke(ring[1]));
        check(contrast(outer, Color::fromRgba8(ring[1].aux_rgba)) >= 3);
    }
}

enum class State { Rest, Hover, Pressed, Selected, Disabled, Focus };
void verifyState(Scene& s, Button& b, State state, float scale) {
    b.hovered = state == State::Hover || state == State::Pressed;
    b.states.pressed = state == State::Pressed;
    b.states.selected = state == State::Selected;
    b.states.enabled = state != State::Disabled;
    s.ctx.focus(state == State::Focus ? &b : nullptr, FocusReason::Keyboard);
    s.frame(112, b.measure(112, 40).height, scale);
    const auto prims = s.list.prims().subspan(1); // Skip the window clear.
    const auto text = std::ranges::find_if(prims, glyph);
    check(text != prims.end() && !b.textTruncated);
    const auto ink = Color::fromRgba8(text->fill_rgba);
    verifyContrast(prims, s.ctx.theme, ink);
    if (state == State::Rest) verifyRestStyle(b.variant, prims, s.ctx.theme, ink);
    if (state == State::Disabled) check(ink == s.ctx.theme.textDisabled);
    if (state == State::Focus) verifyRing(prims, s.ctx.theme);
}

void verifyFeedback(Scene& s, Button& b, float scale) {
    gfx::SoftwareBackend renderer;
    const auto height = unsigned(std::ceil(b.measure(112, 40).height * scale));
    check(renderer.resize(unsigned(112 * scale), height));
    std::vector<std::vector<std::uint8_t>> previous;
    for (auto state : {State::Rest, State::Hover, State::Pressed, State::Selected,
                       State::Disabled, State::Focus}) {
        verifyState(s, b, state, scale);
        renderer.render(s.list, s.ctx.glyphs.atlas, s.ctx.sprites.atlas);
        const auto frame = renderer.pixels();
        for (const auto& other : previous)
            check(!std::ranges::equal(frame, other));
        previous.emplace_back(frame.begin(), frame.end());
    }
}

void verifyStates(Scene& s, Button& b) {
    for (auto size : sizes) {
        b.buttonSize = size;
        for (float scale : {1.f, 1.25f, 1.5f, 2.f}) verifyFeedback(s, b, scale);
    }
}

void matrix(const gfx::FontFace& face) {
    Scene s(face);
    auto& b = s.root.emplace<Button>("Action");
    s.frame();
    for (auto theme : themes) {
        s.ctx.theme = themeTokens(theme);
        for (auto variant : variants) {
            b.variant = variant;
            try {
                verifyStates(s, b);
            } catch (...) {
                std::cerr << "theme " << int(theme) << ", variant " << int(variant) << '\n';
                throw;
            }
        }
    }
}

std::vector<gfx::DrawPrim> primitives(const Scene& s, const Widget& w) {
    std::vector<gfx::DrawPrim> result;
    const auto id = semanticHash(w.semanticId);
    for (const auto& p : s.list.prims())
        if (p.semantic_id == id) result.push_back(p);
    check(!result.empty());
    return result;
}

void verifyTransparent(const Scene& s, const Button& b) {
    const auto ps = primitives(s, b);
    const bool outline = b.variant == ButtonVariant::Outline;
    if (outline) {
        check(stroke(ps.front()) && ps.front().param_8_8 == 256);
        check(ps.front().aux_rgba == s.ctx.theme.border.rgba8());
    }
    const auto ink = std::span(ps).subspan(outline ? 1 : 0);
    check(!ink.empty());
    for (const auto& p : ink) check(glyph(p) && p.fill_rgba == s.ctx.theme.textDisabled.rgba8());
}

void disabledButtons(const gfx::FontFace& face) {
    Scene s(face);
    auto& row = s.root.emplace<FlexBox>();
    auto& ghost = row.emplace<Button>("Ghost", ButtonVariant::Ghost);
    auto& link = row.emplace<Button>("Link", ButtonVariant::AccentText);
    auto& outline = row.emplace<Button>("Outline", ButtonVariant::Outline);
    auto& tool = row.emplace<ToolButton>("+", "Add");
    const std::array<Button*, 4> controls{&ghost, &link, &outline, &tool};
    for (auto* b : controls) {
        b->semanticId = b->accessibleName;
        b->hovered = b->states.checked = true;
    }
    row.states.enabled = false;
    using Preset = ButtonStylePreset;
    for (auto style : {Preset::Classic, Preset::Pill, Preset::Outline}) {
        s.ctx.setButtonStyle(style);
        s.frame(480, 36);
        for (auto* b : controls) verifyTransparent(s, *b);
        tool.variant = ButtonVariant::Primary;
    }
}

bool focusDot(const gfx::DrawPrim& p) {
    return p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) && p.x1 - p.x0 == 1 && p.y1 - p.y0 == 1;
}

void verifyControlFocus(Scene& s, Button& b, float radius, bool dots = false) {
    s.ctx.focus(&b, FocusReason::Keyboard);
    s.frame();
    const auto ps = primitives(s, b);
    check(stroke(ps.back()) && ps.back().p0 == radius);
    check(std::ranges::any_of(ps, focusDot) == dots);
}

void verifyRail(const Scene& s, const Button& b) {
    const auto ps = primitives(s, b);
    check(ps.front().fill_rgba == s.ctx.theme.selection.rgba8());
    check(ps.front().param_8_8 == 0 && ps.front().p0 == s.ctx.itemRadius(7));
    check(std::ranges::none_of(ps, [&](const auto& p) {
        return p.fill_rgba == s.ctx.theme.accent.rgba8() && p.x0 == b.bounds.x + 2 && p.x1 - p.x0 == 3;
    }));
}

void controlFocus(const gfx::FontFace& face) {
    Scene s(face);
    auto& column = s.root.emplace<FlexBox>(Direction::Column);
    auto& tab = column.emplace<TabBar>().addTab("home", "Home");
    auto& header = column.emplace<Accordion>().addSection("Options", nullptr, true);
    auto& rail = column.emplace<NavRail>();
    auto& item = rail.addItem("inbox", "Inbox", "I");
    rail.select("inbox");
    auto& toggle = column.emplace<ToggleSwitch>("Enabled", true);
    toggle.semanticId = "switch";
    auto& back = column.emplace<PageHeader>("Details").back;
    back.semanticId = "back";
    using Preset = ButtonStylePreset;
    for (auto preset : {Preset::Classic, Preset::Pill, Preset::Square}) {
        s.ctx.setButtonStyle(preset);
        s.frame();
        verifyControlFocus(s, tab, std::round(s.ctx.itemRadius(6)));
        verifyControlFocus(s, header, std::round(s.ctx.itemRadius(6)));
        verifyControlFocus(s, toggle, std::round(s.ctx.itemRadius(6)));
        verifyControlFocus(s, item, std::round(s.ctx.itemRadius(7)));
        verifyRail(s, item);
        const float radius = resolveButtonMetrics(preset).radius;
        verifyControlFocus(s, back, radius, preset == Preset::Classic);
        const auto ps = primitives(s, back);
        check(stroke(ps.front()) && ps.front().p0 == radius);
    }
}

void customBackground(const gfx::FontFace& face) {
    struct CustomButton final : Button {
        bool custom{};
        void paint(Painter& p, UiContext& c) override {
            if (custom) c.fill(p, bounds, c.theme.surfaceRaised, 6);
            else paintBackground(p, c, 8);
        }
    };
    Scene s(face);
    auto& button = s.root.emplace<CustomButton>();
    button.semanticId = "custom";
    s.frame();
    verifyControlFocus(s, button, 8, true);
    button.custom = true;
    verifyControlFocus(s, button, 6);
    button.custom = false;
    verifyControlFocus(s, button, 8, true);
}

void solidEdges(const gfx::FontFace& face) {
    Scene s(face);
    auto& b = s.root.emplace<Button>("Save", ButtonVariant::Primary);
    s.ctx.setTheme(themeTokens(Theme::Nord));
    s.frame(120, 34);
    const auto ps = s.list.prims();
    check(ps.size() > 3 && ps[1].fill_rgba == s.ctx.theme.accent.rgba8());
    check(contrast(s.ctx.theme.accent, s.ctx.theme.window) >= 3);
    // Self-bounded solid accents use a harmonized single rim, not a double zebra cage.
    check(glyph(ps[3]));
    s.ctx.focus(&b, FocusReason::Keyboard);
    s.frame(120, 34);
    verifyRing(s.list.prims(), s.ctx.theme);
}

void splitFocusFit(const gfx::FontFace& face, LayoutDirection direction) {
    Scene s(face);
    s.ctx.baseDirection = direction;
    s.ctx.setButtonStyle(ButtonStylePreset::Pill);
    auto& row = s.root.emplace<FlexBox>(Direction::Row, 8.f, 10.f);
    row.align = Align::Start;
    auto& split = row.emplace<SplitButton>("Export", [](PopupMenu& m) { m.addItem("a", "A"); },
                                           ButtonVariant::Primary);
    split.semanticId = "split";
    s.frame();
    const bool rtl = direction == LayoutDirection::Rtl;
    auto verifyHalf = [&](Button& half, bool expectLeading) {
        s.ctx.focus(&half, FocusReason::Keyboard);
        s.frame();
        const auto ps = primitives(s, half);
        const auto ring = std::find_if(ps.rbegin(), ps.rend(), stroke);
        check(ring != ps.rend());
        if (expectLeading) check(ring->p0 > 0 && ring->p3 > 0 && ring->p1 == 0 && ring->p2 == 0);
        else check(ring->p1 > 0 && ring->p2 > 0 && ring->p0 == 0 && ring->p3 == 0);
    };
    verifyHalf(split.primary, !rtl);
    verifyHalf(split.menu, rtl);
}

void fractionalOutline(const gfx::FontFace& face, float scale, bool focus) {
    Scene s(face);
    auto& row = s.root.emplace<FlexBox>();
    row.justify = Justify::Center;
    row.align = Align::Center;
    auto& b = row.emplace<Button>("", ButtonVariant::Outline);
    b.preferred = {80, 32};
    const unsigned width = unsigned(80 * scale) + 21;
    const unsigned height = unsigned(32 * scale) + 21;
    s.frame(width / scale, height / scale, scale);
    if (focus) s.key(Key::Tab);
    s.frame(width / scale, height / scale, scale);
    gfx::SoftwareBackend renderer;
    check(renderer.resize(width, height, gfx::FramebufferFormat::RGBA8));
    renderer.render(s.list, s.ctx.glyphs.atlas, s.ctx.sprites.atlas);
    const auto pixel = [&](unsigned x, unsigned y) {
        const auto rgba = renderer.pixels().subspan(4 * (y * width + x));
        return Color{rgba[0], rgba[1], rgba[2], rgba[3]};
    };
    const auto bounds = s.ctx.physical(b.bounds);
    const auto edge = [](float f) { return unsigned(std::ceil(f - 0.5f)); };
    const auto ink = focus ? s.ctx.theme.focusRing : s.ctx.theme.borderStrong;
    check(pixel(width / 2, height / 2) == s.ctx.theme.window);
    check(pixel(edge(bounds.x), height / 2) == ink);
    check(pixel(edge(bounds.right()) - 1, height / 2) == ink);
    check(pixel(width / 2, edge(bounds.y)) == ink);
    check(pixel(width / 2, edge(bounds.bottom()) - 1) == ink);
}

void toolCaption(Scene& s, ToolButton& labeled, float width, LayoutDirection direction) {
    s.ctx.baseDirection = direction;
    s.frame(width, 30);
    const auto ps = s.list.prims();
    check(!labeled.textTruncated && ps.size() == 5);
    const float gap = direction == LayoutDirection::Rtl ? ps[1].x0 - ps[4].x1 : ps[2].x0 - ps[1].x1;
    check(gap >= 0 && gap <= 11);
}

void sizing(const gfx::FontFace& face) {
    auto button = dsl::button("Save").build();
    check(button->variant == ButtonVariant::Tonal && button->buttonSize == ButtonSize::Regular);
    const auto regular = button->measure(200, 50);
    check(regular.height == 34);
    button->buttonSize = ButtonSize::Compact;
    auto compact = button->measure(200, 50);
    check(compact.height == 30 && compact.width < regular.width);
    auto fixed = dsl::button("Browse", ButtonVariant::Outline).buttonSize(ButtonSize::Compact)
                     .size(128, 42).build();
    check(fixed->measure(200, 50).height == 42 && fixed->measure(200, 50).width == 128);
    fixed->maxSize.width = 100;
    fixed->minSize.height = 44;
    check(fixed->measure(200, 50).width == 100 && fixed->measure(200, 50).height == 44);

    Scene s(face);
    auto tool = dsl::toolButton("+", "Add").buttonSize(ButtonSize::Compact).build();
    check(tool->measure(100, 40).width == 30 && tool->measure(100, 40).height == 30);
    auto& labeled = static_cast<ToolButton&>(s.root.add(
        dsl::toolButton("+", "Add").showTextBesideIcon().buttonSize(ButtonSize::Compact).build()));
    labeled.setMask("plus", gfx::MaskImage{16, 16, std::vector<std::uint8_t>(256, 255)});
    for (auto direction : {LayoutDirection::Ltr, LayoutDirection::Rtl}) {
        toolCaption(s, labeled, 180, direction);
        toolCaption(s, labeled, labeled.measure(120, 30).width, direction);
    }
}

void retained(const gfx::FontFace& face) {
    UiContext ctx(face);
    FlexBox row;
    row.align = Align::Start;
    auto& b = row.emplace<Button>("Save");
    gfx::DrawList list;
    auto render = [&] { ctx.RenderFrame(row, list, 200, 44); };
    render();
    render();
    const auto hits = ctx.retainedHits;
    check(hits && b.bounds.height == 34);
    b.buttonSize = ButtonSize::Compact;
    render();
    check(ctx.retainedHits == hits && b.bounds.height == 30);
    b.variant = ButtonVariant::Outline;
    render();
    check(ctx.retainedHits == hits && stroke(list.prims()[1]));
    render();
    check(ctx.retainedHits == hits + 1);
    b.setLoading(true);
    render();
    check(ctx.retainedHits == hits + 1 && std::ranges::none_of(list.prims(), glyph));
    b.setLoading(false);
    render();
    check(std::ranges::any_of(list.prims(), glyph));
    render();
    check(ctx.retainedHits == hits + 2);
}

void loading(const gfx::FontFace& face) {
    Scene s(face);
    int calls = 0;
    auto& b = s.root.emplace<Button>("Save", ButtonVariant::Primary);
    b.keep(b.clicked.connect([&] { ++calls; }));
    s.frame();
    const auto size = b.measure(120, 40);
    s.ctx.dispatch(s.root, PointerButtonEvent{10, 10, MouseButton::Left, true});
    check(s.ctx.captured() == &b && b.states.pressed);
    b.setLoading(true);
    check(!s.ctx.captured() && !b.states.pressed);
    s.ctx.dispatch(s.root, PointerButtonEvent{10, 10, MouseButton::Left, false});
    check(!s.act(b, SemanticAction::Click)); // Even before the next snapshot.
    s.frame();
    check(b.loading() && b.measure(120, 40).width == size.width);
    check(std::ranges::none_of(s.list.prims(), glyph));
    const auto node = s.ctx.semanticSnapshot()->find(b.nodeId());
    check(node && node->name == "Save" && node->description == "Loading");
    check(node->actions == actionBit(SemanticAction::Focus));
    s.click(b);
    s.key(Key::Space);
    s.key(Key::Return);
    b.activate(s.ctx);
    check(calls == 0 && s.ctx.focused() == &b);
    b.setLoading(false);
    s.key(Key::Return);
    check(calls == 1);
}

void pointerFocusModality(const gfx::FontFace& face) {
    Scene s(face);
    auto& b = s.root.emplace<Button>("Save");
    s.frame();
    s.ctx.focus(&b, FocusReason::Keyboard);
    check(s.ctx.focused() == &b && s.ctx.focusVisible());
    const auto box = b.bounds;
    const PointerButtonEvent down{box.x + box.width * 0.5f, box.y + box.height * 0.5f,
                                  MouseButton::Left, true};
    check(s.ctx.dispatch(s.root, down));
    check(s.ctx.focused() == &b && b.states.pressed);
    check(s.ctx.inputModality() == InputModality::Pointer && !s.ctx.focusVisible());
    s.ctx.dispatch(s.root, PointerButtonEvent{down.x, down.y, MouseButton::Left, false});
}

void loadingClock(const gfx::FontFace& face) {
    HeadlessEventLoop loop;
    auto window = window::Window::createHeadless({}, loop);
    Scene s(face, &loop);
    s.ctx.window = window.get();
    auto& tool = s.root.add(dsl::toolButton("+", "Add").loading().build());
    auto frame = [&] {
        s.frame(34, 34);
        auto prims = s.list.prims();
        check(prims.size() == 4);
        return prims[1].x1 - prims[1].x0;
    };
    const auto initial = frame();
    check(frame() == initial && loop.activeTimerCount() == 1);
    loop.advance(Clock::Time(160));
    loop.run();
    check(frame() < initial);
    s.ctx.reducedMotion = true;
    loop.advance(Clock::Time(160));
    loop.run();
    const auto still = frame();
    loop.advance(Clock::Time(160));
    check(frame() == still && loop.activeTimerCount() == 0);
    s.ctx.reducedMotion = false;
    frame();
    s.ctx.destroyLater(tool);
    s.ctx.flushDeferred();
    loop.advance(Clock::Time(160));
    loop.run();
    check(loop.activeTimerCount() == 0);
}

void verifyCheckedAppearance(Scene& s, ToggleButton& pin) {
    s.frame(80, 30);
    const auto node = s.ctx.semanticSnapshot()->find(pin.nodeId());
    check(node && node->role == SemanticRole::Toggle && node->states.checked);
    ButtonVisualState state{};
    state.variant = ButtonVariant::Ghost;
    state.size = ButtonSize::Compact;
    state.enabled = true;
    state.hovered = pin.hovered;
    state.focused = pin.states.focused;
    state.checked = true;
    const auto expected = resolveButtonAppearance(s.ctx.theme, s.ctx.style, state, pin.bounds.height);
    check(expected.fill.a > 0 && s.list.prims()[1].fill_rgba == expected.fill.premultipliedRgba8());
}

void toggleInteraction(const gfx::FontFace& face) {
    Observable<bool> pinned(false);
    int changes = 0, clicks = 0;
    Scene s(face);
    auto button = dsl::toggleButton("Pin", false, ButtonVariant::Ghost)
                      .buttonSize(ButtonSize::Compact).bind(pinned)
                      .onChange([&](bool) { ++changes; }).onClick([&] { ++clicks; }).build();
    auto& pin = *button;
    s.root.add(std::move(button));
    s.frame(80, 30);
    s.click(pin);
    check(pinned.get());
    verifyCheckedAppearance(s, pin);
    pin.setChecked(true);
    s.key(Key::Space, true);
    check(changes == 1 && clicks == 1);
    check(s.act(pin, SemanticAction::Toggle));
    check(!pinned.get() && clicks == 2);
    pinned.set(true);
    check(pin.states.checked);
    check(changes == 3 && clicks == 2);
    s.key(Key::Return);
    check(!pinned.get() && changes == 4 && clicks == 3);
    pin.setLoading(true);
    s.click(pin);
    pin.activate(s.ctx);
    check(!pin.states.checked && clicks == 3);
    pin.setLoading(false);
    pin.states.enabled = false;
    s.click(pin);
    check(!pin.states.checked && clicks == 3);
}

void formats(PopupMenu& menu) {
    menu.addItem("off", "Unavailable").states.enabled = false;
    menu.addItem("png", "PNG");
    menu.addSeparator();
    menu.addItem("pdf", "PDF");
}

void pillInsets(const gfx::FontFace& face, LayoutDirection direction) {
    Scene s(face);
    auto& row = s.root.emplace<FlexBox>();
    row.align = Align::Start;
    auto& button = row.emplace<Button>("Save");
    auto& menu = row.emplace<MenuButton>("Save", formats);
    button.semanticId = "save";
    menu.semanticId = "menu";
    button.centered = menu.centered = false;
    button.preferred.width = menu.preferred.width = 150;
    s.ctx.baseDirection = direction;
    s.ctx.setButtonStyle(ButtonStylePreset::Pill);
    const bool rtl = direction == LayoutDirection::Rtl;
    const auto metrics = resolveButtonMetrics(ButtonStylePreset::Pill);
    for (auto size : sizes) {
        button.buttonSize = menu.buttonSize = size;
        s.frame();
        const float padding = size == ButtonSize::Compact ? metrics.compactPadding : metrics.padding;
        for (auto* b : std::array<Button*, 2>{&button, &menu}) {
            const auto ps = primitives(s, *b);
            check(!b->textTruncated && std::ranges::any_of(ps, glyph));
            for (const auto& p : ps) {
                if (!glyph(p)) continue;
                check(p.x0 >= b->bounds.x + padding - 2 && p.x1 <= b->bounds.right() - padding + 2);
            }
        }
        const auto ps = primitives(s, menu);
        check(ps.back().kind == std::uint8_t(gfx::PrimKind::Capsule));
        const float center = ps.back().p0;
        check((rtl ? center - menu.bounds.x : menu.bounds.right() - center) == padding + 10);
    }
}

FlexBox& toolbar(Scene& s) {
    auto& row = s.root.emplace<FlexBox>(Direction::Row, 8.f, 10.f);
    row.align = Align::Start;
    row.justify = Justify::Center;
    return row;
}

void menuKeyboard(const gfx::FontFace& face) {
    Scene s(face);
    std::vector<std::string> commands;
    auto button = dsl::menuButton("Export", formats).id("export")
                      .onTriggered([&](std::string key) { commands.push_back(key); }).build();
    auto& b = *button;
    toolbar(s).add(std::move(button));
    s.frame();
    s.key(Key::Tab);
    s.key(Key::Return);
    auto* popup = s.root.top();
    check(popup && b.states.expanded && s.ctx.focused() == popup);
    check(popup->find("export/menu/png")->states.selected);
    s.key(Key::Return, true);
    check(s.root.top() == popup && commands.empty());
    s.key(Key::Down);
    s.key(Key::Space);
    check(commands == std::vector<std::string>{"pdf"});
    check(!b.states.expanded && s.ctx.focused() == &b);
    s.frame();
    check(s.act(b, SemanticAction::Click));
    s.key(Key::Escape);
    check(!s.root.top() && commands.size() == 1);
}

void menuPointer(const gfx::FontFace& face) {
    Scene s(face);
    int openings = 0;
    std::string command;
    auto& b = toolbar(s).emplace<MenuButton>("Export", [&](PopupMenu& menu) {
        ++openings;
        formats(menu);
    });
    b.keep(b.triggered.connect([&](std::string key) { command = key; }));
    s.frame();
    s.click(b);
    check(s.root.top() && !s.root.top()->children()[1]->states.selected);
    s.click(b);
    check(!s.root.top() && command.empty());
    s.click(b);
    check(openings == 2 && b.states.expanded);
    auto& pdf = *s.root.top()->children().back();
    s.click(pdf);
    check(command == "pdf" && !b.states.expanded);
    s.click(b);
    s.ctx.dispatch(s.root, PointerButtonEvent{5, 5, MouseButton::Left, true});
    s.ctx.dispatch(s.root, PointerButtonEvent{5, 5, MouseButton::Left, false});
    check(!b.states.expanded && s.ctx.focused() == &b);
}

void menuLifetime(const gfx::FontFace& face) {
    Scene s(face);
    MenuButton orphan("Export", formats);
    check(!orphan.open(s.ctx));
    auto& row = toolbar(s);
    auto& empty = row.emplace<MenuButton>("Empty", [](PopupMenu& popup) { popup.addSeparator(); });
    MenuButton* owner{};
    owner = &row.emplace<MenuButton>("Export", [&](PopupMenu& popup) {
        check(!owner->open(s.ctx));
        owner->setLoading(true);
        formats(popup);
    });
    s.frame();
    check(!empty.open(s.ctx) && !owner->open(s.ctx));
    check(!owner->states.expanded && !s.root.top());
    auto& b = row.emplace<MenuButton>("Export", formats);
    s.frame();
    check(b.open(s.ctx));
    s.ctx.destroyLater(b);
    s.ctx.flushDeferred();
    s.ctx.setButtonStyle(ButtonStylePreset::Soft);
    s.frame();
    s.key(Key::Return);
    check(!s.root.top());
}

void splitNavigation(Scene& s, SplitButton& b, bool rtl) {
    s.key(Key::Tab);
    check(s.ctx.focused() == &b.primary);
    s.key(rtl ? Key::Left : Key::Right);
    check(s.ctx.focused() == &b.menu);
    s.key(rtl ? Key::Right : Key::Left);
    check(s.ctx.focused() == &b.primary);
    s.key(Key::Down);
    auto* popup = s.root.top();
    check(popup && popup->bounds.y == b.bounds.bottom());
    check(rtl ? popup->bounds.right() == b.bounds.right() : popup->bounds.x == b.bounds.x);
    s.key(Key::Escape);
    check(s.ctx.focused() == &b.primary);
    s.key(Key::Tab);
    check(s.ctx.focused() == &b.menu);
    s.key(Key::Space);
    s.key(Key::Return);
    check(s.ctx.focused() == &b.menu);
}

void splitInteraction(const gfx::FontFace& face, LayoutDirection direction) {
    Scene s(face);
    int defaults = 0;
    std::vector<std::string> commands;
    auto button = dsl::splitButton("Save", formats).id("save").variant(ButtonVariant::Primary)
                      .onClick([&] { ++defaults; })
                      .onTriggered([&](std::string key) { commands.push_back(key); })
                      .buttonSize(ButtonSize::Compact).build();
    auto& b = *button;
    toolbar(s).add(std::move(button));
    s.ctx.baseDirection = direction;
    s.frame();
    const bool rtl = direction == LayoutDirection::Rtl;
    check(b.bounds.height == 30 && b.menu.bounds.width == 30);
    check((b.menu.bounds.x < b.primary.bounds.x) == rtl);
    check(b.find("save/primary") == &b.primary && b.find("save/options") == &b.menu);
    splitNavigation(s, b, rtl);
    check(defaults == 0 && commands == std::vector<std::string>{"png"});
    s.click(b.primary);
    check(defaults == 1 && !s.root.top());
    s.click(b.menu);
    check(s.root.top() && defaults == 1);
    s.key(Key::Escape);
    b.setLoading(true);
    s.click(b.primary);
    s.click(b.menu);
    check(defaults == 1 && !s.root.top());
    b.setLoading(false);
    b.states.enabled = false;
    s.frame();
    s.click(b.primary);
    s.click(b.menu);
    check(!b.menu.open(s.ctx) && defaults == 1 && !s.root.top());
}

void liveToolbar(const gfx::FontFace& face, LayoutDirection direction) {
    Scene s(face);
    s.ctx.baseDirection = direction;
    auto& row = toolbar(s);
    auto& tool = row.emplace<ToolButton>("+", "Add");
    auto& toggle = row.emplace<ToggleButton>("Pin", true);
    auto& menu = row.emplace<MenuButton>("View", formats);
    auto& split = row.emplace<SplitButton>("Save", formats);
    using Preset = ButtonStylePreset;
    for (auto preset : {Preset::Classic, Preset::Pill, Preset::Square, Preset::ModernFlat,
                        Preset::Outline, Preset::Soft, Preset::Compact}) {
        s.ctx.setButtonStyle(preset);
        s.frame();
        const auto height = resolveButtonMetrics(preset).height;
        check(tool.bounds.width == height && menu.bounds.height == height);
        check(toggle.states.checked && toggle.bounds.height == height);
        check(split.menu.bounds.width == height && split.primary.bounds.height == height);
        check((split.menu.bounds.x < split.primary.bounds.x) == (direction == LayoutDirection::Rtl));
        s.click(split.menu);
        check(split.menu.states.expanded);
        s.key(Key::Escape);
        check(!split.menu.states.expanded);
    }
    s.ctx.focus(&menu, FocusReason::Keyboard);
    check(menu.open(s.ctx));
    menu.states.selected = true;
    auto* popup = s.root.top();
    s.ctx.setButtonStyle(Preset::Pill);
    s.frame();
    check(menu.states.expanded && s.root.top() == popup);
    check(std::ranges::none_of(primitives(s, menu), [](const gfx::DrawPrim& p) {
        return p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) && p.x1 - p.x0 == 12 && p.y1 - p.y0 == 2;
    }));
    check(popup && popup->bounds.y == menu.bounds.bottom());
    check(direction == LayoutDirection::Rtl ? popup->bounds.right() == menu.bounds.right()
                                            : popup->bounds.x == menu.bounds.x);
    s.key(Key::Escape);
    check(s.ctx.focused() == &menu);
}

void splitOverride(const gfx::FontFace& face) {
    Scene s(face);
    auto button = dsl::splitButton("Save", formats).buttonStyle(ButtonStylePreset::Compact).loading().build();
    auto& split = *button;
    toolbar(s).add(std::move(button));
    s.ctx.setButtonStyle(ButtonStylePreset::Pill);
    s.frame();
    check(split.menu.bounds.width == 28 && split.primary.bounds.height == 28);
    check(split.loading() && split.menu.loading());
    split.buttonStyleOverride.reset();
    s.frame();
    check(split.menu.bounds.width == 36 && split.primary.bounds.height == 36);
    s.click(split.menu);
    check(!s.root.top());
    split.setLoading(false);
    s.click(split.menu);
    check(s.root.top());
    s.ctx.setButtonStyle(ButtonStylePreset::Compact);
    s.frame();
    check(s.root.top() && s.root.top()->bounds.y == split.bounds.bottom());
    check(s.root.top()->bounds.x == split.bounds.x);
    s.key(Key::Escape);
}

enum class Decision { Accept, Cancel, Escape, Explicit };

void confirmation(const gfx::FontFace& face, Decision decision) {
    Scene s(face);
    auto& opener = s.root.emplace<Button>("Open");
    s.frame();
    s.key(Key::Tab);
    const bool destructive = decision != Decision::Accept;
    auto dialog = destructive
        ? std::make_unique<ConfirmDialog>("Remove file?", "This cannot be undone.", "Remove",
                                          ConfirmationKind::Destructive)
        : std::make_unique<ConfirmDialog>("Save changes?", "Update the file.", "Save");
    auto& buttons = dialog->buttonBar.children();
    auto& cancel = *buttons.front();
    auto& confirm = dynamic_cast<Button&>(*buttons.back());
    check(confirm.variant == (destructive ? ButtonVariant::Danger : ButtonVariant::Primary));
    std::vector<bool> results;
    dialog->keep(dialog->finished.connect([&](bool accepted) { results.push_back(accepted); }));
    s.root.push(std::move(dialog), s.ctx);
    s.frame();
    check(s.ctx.focusVisible());
    check(s.ctx.focused() == (destructive ? &cancel : &confirm));
    if (decision == Decision::Explicit) {
        s.ctx.focus(nullptr);
        s.key(Key::Return);
        check(s.root.top() && results.empty());
        s.ctx.focus(&cancel);
        s.key(Key::Tab);
        check(s.ctx.focused() == &confirm);
    }
    s.key(decision == Decision::Escape ? Key::Escape : Key::Return);
    check(!s.root.top() && s.ctx.focused() == &opener);
    check(results == std::vector<bool>{decision == Decision::Accept || decision == Decision::Explicit});
}
} // namespace

int main() {
    try {
        auto face = nuski::gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        matrix(*face);
        disabledButtons(*face);
        controlFocus(*face);
        customBackground(*face);
        solidEdges(*face);
        splitFocusFit(*face, LayoutDirection::Ltr);
        splitFocusFit(*face, LayoutDirection::Rtl);
        pillInsets(*face, LayoutDirection::Ltr);
        pillInsets(*face, LayoutDirection::Rtl);
        for (float scale : {1.f, 1.25f, 1.5f, 2.f})
            for (bool focused : {false, true}) fractionalOutline(*face, scale, focused);
        sizing(*face);
        retained(*face);
        loading(*face);
        pointerFocusModality(*face);
        loadingClock(*face);
        toggleInteraction(*face);
        menuKeyboard(*face);
        menuPointer(*face);
        menuLifetime(*face);
        splitInteraction(*face, LayoutDirection::Ltr);
        splitInteraction(*face, LayoutDirection::Rtl);
        liveToolbar(*face, LayoutDirection::Ltr);
        liveToolbar(*face, LayoutDirection::Rtl);
        splitOverride(*face);
        for (auto decision : {Decision::Accept, Decision::Cancel, Decision::Escape, Decision::Explicit})
            confirmation(*face, decision);
        std::cout << "Button tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
