// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/overlays.h>
#include "chrome.h"

#include <algorithm>
#include <utility>

namespace nuski::ui {
namespace {
constexpr float arrowSlot = 20.f;

bool menuKey(Key key) {
    return key == Key::Down || key == Key::F4;
}

OverlayStack* menuHost(MenuButton& button) {
    if (button.loading() || !button.interactive() || button.states.expanded) return nullptr;
    auto* host = OverlayStack::ancestor(button);
    return host && button.within(*host->focusScope()) ? host : nullptr;
}

bool hasCommands(const PopupMenu& menu) {
    return std::ranges::any_of(menu.children(), [](const auto& item) {
        return item->visible && item->role == SemanticRole::MenuItem;
    });
}
} // namespace

MenuButton::MenuButton(std::string caption, std::function<void(PopupMenu&)> populate, ButtonVariant variant)
    : Button(std::move(caption), variant), populate_(std::move(populate)) {}

SizeF MenuButton::measure(float, float) {
    if (compactDesktop())
        return sized({showLabel ? std::ceil(textWidth(accessibleName, 12.5f)) + 34 : 25.f, 25});
    if (!showLabel) return sized({buttonExtent(), buttonExtent()});
    return sized({textWidth(accessibleName) + buttonExtent() - 6 + arrowSlot, buttonExtent()});
}

void MenuButton::paint(Painter& p, UiContext& c) {
    paintBackground(p, c, 6);
    if (!dynamic_cast<const SplitButton*>(parent()) && paintLoading(p, c)) return;
    auto arrow = bounds;
    const auto color = foreground(c);
    if (showLabel) {
        const bool rtl = resolvedDirection() == LayoutDirection::Rtl;
        const auto pad = c.compactDesktop() ? 6.f : 9.f;
        auto text = inset(bounds, pad, 0);
        text.width = std::max(0.f, text.width - arrowSlot);
        if (rtl) text.x += arrowSlot;
        textTruncated = chrome::buttonText(p, c, text, accessibleName, color, centered);
        arrow.width = arrowSlot;
        const auto edge = c.compactDesktop() ? 2.f : 5.f;
        arrow.x = rtl ? bounds.x + edge : bounds.right() - arrowSlot - edge;
    }
    chrome::chevronDown(p, c, arrow, color);
}

void MenuButton::bindPopup(PopupMenu& popup) {
    WeakRef<MenuButton> self(*this);
    popup.keep(popup.triggered.connect(self, [](MenuButton& button, std::string key) {
        if (!button.loading() && button.interactive()) button.triggered.emit(std::move(key));
    }));
    popup.keep(popup.dismissed.connect(self, [](MenuButton& button) {
        button.popup_ = {};
        button.states.expanded = false;
    }));
}

bool MenuButton::showPopup(UiContext& c, bool keyboard) {
    auto* stack = menuHost(*this);
    if (!stack || !populate_ || popup_.alive()) return false;
    auto popup = std::make_unique<PopupMenu>();
    popup->semanticId = semanticId + "/menu";
    popup->layoutDirection = resolvedDirection();
    WeakRef<MenuButton> self(*this);
    // Guard recursive opens and recheck the host after invoking application code.
    popup_ = WeakRef<PopupMenu>(*popup);
    populate_(*popup);
    if (!self.alive() || menuHost(*this) != stack || !hasCommands(*popup)) return false;
    const auto* split = dynamic_cast<const SplitButton*>(parent());
    const auto anchor = split ? split->bounds : bounds;
    popup->minimumWidth = std::max(popup->minimumWidth, anchor.width);
    if (keyboard) popup->highlightFirst();
    bindPopup(*popup);
    states.expanded = true;
    stack->push(std::move(popup), c, anchor, WeakRef<Widget>(*this));
    if (self.alive()) Button::activate(c);
    return true;
}

bool MenuButton::open(UiContext& c) {
    return showPopup(c, true);
}

void MenuButton::activate(UiContext& c) {
    showPopup(c, c.inputModality() == InputModality::Keyboard);
}

bool MenuButton::onPointer(const PointerButtonEvent& e, UiContext& c) {
    // Let the overlay stack dismiss the entire menu chain on a second press.
    return !states.expanded && Button::onPointer(e, c);
}

bool MenuButton::onKey(const KeyEvent& e, UiContext& c) {
    if (e.key != Key::Return && e.key != Key::Space && !menuKey(e.key)) return false;
    if (!e.repeat) open(c);
    return true;
}

SplitButton::SplitButton(std::string caption, std::function<void(PopupMenu&)> populate, ButtonVariant variant)
    : primary(emplace<Button>(std::move(caption), variant)),
      menu(emplace<MenuButton>(primary.accessibleName + " options", std::move(populate), variant)),
      variant(variant) {
    menu.showLabel = false;
}

void SplitButton::setLoading(bool busy) {
    primary.setLoading(busy);
    menu.setLoading(busy);
}

void SplitButton::syncParts() {
    primary.buttonSize = menu.buttonSize = buttonSize;
    primary.variant = menu.variant = variant;
    if (semanticId.empty()) return;
    if (primary.semanticId.empty()) primary.semanticId = semanticId + "/primary";
    if (menu.semanticId.empty()) menu.semanticId = semanticId + "/options";
}

SizeF SplitButton::measure(float width, float height) {
    syncParts();
    const auto action = primary.measureCached(width, height);
    const auto arrow = menu.measureCached(width, height);
    return sized({action.width + arrow.width, std::max(action.height, arrow.height)});
}

void SplitButton::arrange(RectF box) {
    syncParts();
    setBounds(box);
    const bool rtl = resolvedDirection() == LayoutDirection::Rtl;
    const float arrow = std::min(menu.measureCached(box.width, box.height).width, box.width * 0.5f);
    primary.arrange({rtl ? box.x + arrow : box.x, box.y, box.width - arrow, box.height});
    menu.arrange({rtl ? box.x : box.right() - arrow, box.y, arrow, box.height});
}

bool SplitButton::onKey(const KeyEvent& e, UiContext& c) {
    if (menuKey(e.key)) return !e.repeat && menu.open(c);
    if (e.key != Key::Right && e.key != Key::Left) return false;
    const bool rtl = resolvedDirection() == LayoutDirection::Rtl;
    const bool toMenu = (e.key == Key::Left) == rtl;
    auto* target = toMenu ? static_cast<Button*>(&menu) : &primary;
    if (c.focused() == target || !target->interactive()) return false;
    c.focus(target, FocusReason::Keyboard);
    return true;
}

void SplitButton::paintForeground(Painter& p, UiContext& c) {
    const bool rtl = resolvedDirection() == LayoutDirection::Rtl;
    const float x = rtl ? menu.bounds.right() : menu.bounds.x;
    auto color = c.theme.borderStrong;
    if (chrome::filled(primary)) {
        color = variant == ButtonVariant::Danger ? c.theme.onDanger : c.theme.onAccent;
        color.a = 112;
    }
    c.fill(p, {x - 0.5f, bounds.y + 6, 1, bounds.height - 12}, color);
}
} // namespace nuski::ui
