// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/overlays.h>
#include "chrome.h"

#include <algorithm>
#include <array>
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

RectF menuAnchor(const MenuButton& button) {
    const auto* split = dynamic_cast<const SplitButton*>(button.parent());
    return split ? split->bounds : button.bounds;
}

// OverlayStack stores the opening rectangle. A preset change can move the
// opener while its menu is still active, so follow its newly arranged bounds.
class ButtonPopup final : public PopupMenu {
public:
    explicit ButtonPopup(MenuButton& opener) : opener_(opener) {}

    void arrange(RectF box) override {
        opener_.invoke([&](MenuButton& button) {
            if (!parent() || !button.within(*parent())) return;
            const auto area = parent()->bounds;
            const auto anchor = menuAnchor(button);
            if (area.empty() || anchor.empty()) return;
            box.width = std::min(area.width, sized({std::max(box.width, anchor.width), box.height}).width);
            const bool alignEnd = button.resolvedDirection() == LayoutDirection::Rtl ||
                                  anchor.x + box.width > area.right();
            const float x = alignEnd ? anchor.right() - box.width : anchor.x;
            const bool above = anchor.bottom() + box.height > area.bottom();
            const float y = above ? anchor.y - box.height : anchor.bottom();
            box.x = std::clamp(x, area.x, std::max(area.x, area.right() - box.width));
            box.y = std::clamp(y, area.y, std::max(area.y, area.bottom() - box.height));
        });
        PopupMenu::arrange(box);
    }

private:
    WeakRef<MenuButton> opener_;
};
} // namespace

MenuButton::MenuButton(std::string caption, std::function<void(PopupMenu&)> populate, ButtonVariant variant)
    : Button(std::move(caption), variant), populate_(std::move(populate)) {}

SizeF MenuButton::measure(float, float) {
    if (compactDesktop())
        return sized({showLabel ? std::ceil(textWidth(accessibleName, 12.5f)) + 34 : 25.f, 25});
    const auto hint = buttonSizeHint();
    if (!showLabel) return sized({hint.height, hint.height});
    return sized({textWidth(accessibleName) + hint.width + arrowSlot, hint.height});
}

void MenuButton::paint(Painter& p, UiContext& c) {
    const auto color = paintBackground(p, c).text;
    if (!dynamic_cast<const SplitButton*>(parent()) && paintLoading(p, c, color)) return;
    auto arrow = bounds;
    if (showLabel) {
        const bool rtl = resolvedDirection() == LayoutDirection::Rtl;
        const auto padding = std::min(c.compactDesktop() ? 6.f : chrome::buttonPadding(*this, c.style),
                                      std::max(0.f, (bounds.width - arrowSlot) / 2));
        auto text = inset(bounds, padding, 0);
        arrow.width = std::min(arrowSlot, text.width);
        arrow.x = rtl ? text.x : text.right() - arrow.width;
        if (c.compactDesktop()) arrow.x += rtl ? -4.f : 4.f;
        text.width -= arrow.width;
        if (rtl) text.x += arrow.width;
        textTruncated = chrome::buttonText(p, c, text, accessibleName, color, centered);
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
    auto popup = std::make_unique<ButtonPopup>(*this);
    popup->semanticId = semanticId + "/menu";
    popup->layoutDirection = resolvedDirection();
    WeakRef<MenuButton> self(*this);
    // Guard recursive opens and recheck the host after invoking application code.
    popup_ = WeakRef<PopupMenu>(*popup);
    populate_(*popup);
    if (!self.alive() || menuHost(*this) != stack || !hasCommands(*popup)) return false;
    const auto anchor = menuAnchor(*this);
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
    const auto action = chrome::button(primary, c);
    const auto arrow = chrome::button(menu, c);
    const auto color = ensureContrastOnAll(action.text, std::array{
        action.fill.a ? action.fill : c.theme.window, arrow.fill.a ? arrow.fill : c.theme.window}, 3);
    c.fill(p, {x - 0.5f, bounds.y + 6, 1, bounds.height - 12}, color);
}
} // namespace nuski::ui
