// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <source_location>

using namespace nuski;
using namespace nuski::ui;

namespace {
void check(bool ok, std::source_location at = std::source_location::current()) {
    if (ok) return;
    std::cerr << at.file_name() << ':' << at.line() << '\n';
    std::abort();
}

bool rounded(const gfx::DrawPrim& prim) {
    const auto kind = gfx::PrimKind(prim.kind);
    if (kind != gfx::PrimKind::RoundedRect && kind != gfx::PrimKind::Shadow) return false;
    return prim.p0 || prim.p1 || prim.p2 || prim.p3;
}

void checkSquare(const gfx::DrawList& list) {
    check(!list.prims().empty());
    check(std::ranges::none_of(list.prims(), rounded));
    for (auto clip : list.clips()) check(!clip.r_tl && !clip.r_tr && !clip.r_br && !clip.r_bl);
}

void checkChevron(const gfx::DrawList& list, RectF slot, float scale) {
    for (const auto& prim : list.prims()) {
        if (gfx::PrimKind(prim.kind) != gfx::PrimKind::GlyphMask) continue;
        if (std::abs(prim.x1 - prim.x0 - 12 * scale) > .6f) continue;
        if (std::abs(prim.x1 + prim.x0 - (slot.x + slot.right()) * scale) > 1.1f) continue;
        if (std::abs(prim.y1 + prim.y0 - (slot.y + slot.bottom()) * scale) <= 1.1f) return;
    }
    check(false);
}

void checkTransparentControl(const gfx::DrawList& list, RectF box) {
    const bool paintedFill = std::ranges::any_of(list.prims(), [&](const gfx::DrawPrim& p) {
        if (gfx::PrimKind(p.kind) != gfx::PrimKind::RoundedRect || (p.fill_rgba & 0xffu) == 0) return false;
        const bool sameX = std::abs(p.x0 - box.x) <= 1.5f && std::abs(p.x1 - box.right()) <= 1.5f;
        const bool sameY = std::abs(p.y0 - box.y) <= 1.5f && std::abs(p.y1 - box.bottom()) <= 1.5f;
        return sameX && sameY;
    });
    check(!paintedFill);
}

void controls(gfx::FontFace face, Theme theme, float scale) {
    UiContext c(std::move(face), themeTokens(theme));
    gfx::DrawList list;
    OverlayStack root;
    auto& page = root.emplace<FlexBox>(Direction::Column, 3.0f);
    auto& combo = page.emplace<ComboBox>(std::vector<std::string>{"All", "One"});
    auto& menu = page.emplace<MenuButton>("Actions", [](PopupMenu& popup) {
        popup.addItem("a", "One");
        popup.addItem("b", "Two");
    });
    auto& tool = page.emplace<ToolButton>("+", "Add");
    auto& disabledTool = page.emplace<ToolButton>("-", "Remove");
    disabledTool.states.enabled = false;
    page.emplace<CheckBox>("Preview", true);
    page.emplace<ToggleSwitch>("Enable", true);
    auto& entry = page.emplace<LineEdit>("Example");
    auto& primary = page.emplace<Button>("Save", ButtonVariant::Primary);
    auto& danger = page.emplace<Button>("Delete", ButtonVariant::Danger);
    auto& outline = page.emplace<Button>("Browse", ButtonVariant::Outline);
    auto render = [&] { c.RenderFrame(root, list, 350, 420, scale); };
    render();
    check(std::ranges::any_of(list.prims(), rounded));
    c.setCompactDesktop(true);
    render();
    checkSquare(list);
    checkTransparentControl(list, c.physical(disabledTool.bounds));
    check(combo.bounds.height == 25 && menu.bounds.height == 25 && entry.bounds.height == 25);
    checkChevron(list, {combo.bounds.right() - 21, combo.bounds.y, 21, 25}, scale);
    checkChevron(list, {menu.bounds.right() - 22, menu.bounds.y, 20, 25}, scale);
    c.focus(&primary);
    c.setFocusVisible(true);
    tool.hovered = combo.hovered = primary.hovered = danger.hovered = outline.hovered = true;
    menu.states.pressed = true;
    render();
    checkSquare(list);
    // Compact desktop buttons use clean focus rings without cramped inner focus dots.
    const auto focusDots = std::ranges::count_if(list.prims(), [](const gfx::DrawPrim& p) {
        return p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) && p.x1 - p.x0 == 1 && p.y1 - p.y0 == 1;
    });
    check(focusDots == 0);
    c.focus(&combo);
    menu.states.pressed = false;
    check(combo.open(c));
    render();
    checkSquare(list);
    check(combo.states.expanded && root.top());
    root.close(c);
    check(menu.open(c));
    render();
    checkSquare(list);
    check(menu.states.expanded && root.top());
    root.close(c);
    root.push(std::make_unique<ModalDialog>("Options"), c);
    render();
    checkSquare(list);
    root.close(c);
    c.setCompactDesktop(false);
    render();
    check(std::ranges::any_of(list.prims(), rounded));
    check(combo.bounds.height == 34 && entry.bounds.height == 34);
}

void longMenu(gfx::FontFace face) {
    UiContext c(std::move(face));
    c.setCompactDesktop(true);
    gfx::DrawList list;
    OverlayStack root;
    auto& page = root.emplace<FlexBox>(Direction::Column);
    std::vector<std::string> clients;
    for (int i = 0; i < 60; ++i) clients.push_back("Item " + std::to_string(i));
    auto& box = page.emplace<ComboBox>(std::move(clients));
    auto draw = [&] { c.RenderFrame(root, list, 320, 220, 1.5f); };
    draw();
    check(box.open(c));
    draw();
    auto* menu = root.top();
    check(menu && menu->children().back()->clippedBounds.empty());
    const auto r = menu->bounds;
    const float x = r.right() - 7, y = r.bottom() - 2;
    auto send = [&](window::InputEvent e) { return c.dispatch(root, e); };
    check(send(PointerButtonEvent{x, r.y + 6, MouseButton::Left, true}));
    check(send(PointerMoveEvent{x, y}));
    check(send(PointerButtonEvent{x, y, MouseButton::Left, false}));
    draw();
    checkSquare(list);
    check(root.top() == menu && box.currentIndex() == 0);
    const auto last = menu->children().back()->clippedBounds;
    check(last.height == 24 && menu->children().front()->clippedBounds.empty());
    check(send(PointerButtonEvent{last.x + 10, last.y + 10, MouseButton::Left, true}));
    check(send(PointerButtonEvent{last.x + 10, last.y + 10, MouseButton::Left, false}));
    check(box.currentIndex() == 59 && !root.top());
}

void densityCompact(gfx::FontFace face) {
    UiContext c(std::move(face));
    c.setUiDensity(UiDensity::Compact);
    gfx::DrawList list;
    OverlayStack root;
    auto& page = root.emplace<FlexBox>(Direction::Column, 0.f, 0.f);
    auto& tabs = page.emplace<TabBar>();
    auto& tab = tabs.addTab("home", "Home", true);
    auto& split = page.emplace<Splitter>(std::make_unique<Label>("Left"), std::make_unique<Label>("Right"));
    split.flexGrow = 1.f;
    split.thickness = 5.f;
    split.minPaneSize = 20.f;
    auto& status = page.emplace<StatusBar>();
    status.setSegment("state", "Ready");
    c.RenderFrame(root, list, 480, 180);
    check(tab.bounds.height == 28);
    check(split.dividerBounds().width == 5);
    check(status.bounds.height == 24);
    const auto dots = std::ranges::count_if(list.prims(), [&](const gfx::DrawPrim& prim) {
        return prim.fill_rgba == c.theme.divider.rgba8() &&
               std::abs(prim.x1 - prim.x0 - 2) < .2f && std::abs(prim.y1 - prim.y0 - 2) < .2f;
    });
    check(dots >= 7);
}

void scrolling(gfx::FontFace face) {
    UiContext c(std::move(face));
    c.setCompactDesktop(true);
    gfx::DrawList list;
    TextEdit edit("first\na\nb\nc\nd\ne\nf\ng\nh\ni\nj\nlast");
    edit.wordWrap = true;
    c.RenderFrame(edit, list, 180, 88);
    c.focus(&edit);
    edit.select(0, 0);
    c.RenderFrame(edit, list, 180, 88);
    checkSquare(list);
    check(edit.contentHeight(c) == 12 * 21 + 4);
    check(edit.canConsumeScroll(0, 1) && !edit.canConsumeScroll(0, -1));
    auto send = [&](window::InputEvent e) { return c.dispatch(edit, e); };
    check(send(PointerButtonEvent{173, 7, MouseButton::Left, true}));
    check(send(PointerMoveEvent{173, 87}));
    check(send(PointerButtonEvent{173, 87, MouseButton::Left, false}));
    c.RenderFrame(edit, list, 180, 88);
    check(edit.canConsumeScroll(0, -1) && !edit.canConsumeScroll(0, 1));
    check(edit.cursor() == 0 && edit.anchor() == 0);
    check(send(PointerButtonEvent{173, 2, MouseButton::Left, true}));
    check(send(PointerButtonEvent{173, 2, MouseButton::Left, false}));
    check(!edit.canConsumeScroll(0, -1));
    c.RenderFrame(edit, list, 180, 400);
    check(!edit.canConsumeScroll(0, 1));
}
} // namespace

int main() {
    auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(face.has_value());
    for (auto theme : {Theme::Daylight, Theme::Midnight})
        for (float scale : {1.f, 1.25f, 1.5f, 2.f}) controls(*face, theme, scale);
    densityCompact(*face);
    scrolling(*face);
    longMenu(*face);
}
