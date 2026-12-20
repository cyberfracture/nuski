// SPDX-License-Identifier: MIT-0
#include "__WIDGET_HEADER__"

#include <nuski/ui/ui_context.h>

#include <utility>

namespace app {

__WIDGET_CLASS__::__WIDGET_CLASS__(std::string accessibleName)
    : nuski::ui::Widget(nuski::ui::SemanticRole::Button, std::move(accessibleName)) {
    semanticId = "__WIDGET_SNAKE__";
    preferred = {160.0f, 40.0f};
    states.focusable = true;
}

nuski::ui::SizeF __WIDGET_CLASS__::measure(float, float) {
    const float width = textWidth(accessibleName, 14.0f) + 32.0f;
    return sized({width, 40.0f});
}

void __WIDGET_CLASS__::arrange(nuski::ui::RectF box) {
    Widget::arrange(box);
}

void __WIDGET_CLASS__::paint(nuski::ui::Painter& painter, nuski::ui::UiContext& context) {
    auto background = context.theme.accent;
    if (!states.enabled) {
        background = context.theme.surfaceSunken;
    } else if (states.pressed) {
        background = context.theme.accentPressed;
    } else if (hovered) {
        background = context.theme.accentHover;
    }
    const auto foreground = states.enabled ? context.theme.onAccent : context.theme.textDisabled;

    context.fill(painter, bounds, background, 8.0f);
    if (states.focused) {
        context.outline(painter, bounds, context.theme.focusRing, 8.0f, 2.0f);
    }
    (void)context.text(painter, nuski::ui::inset(bounds, 12.0f, 0.0f), accessibleName,
                       foreground, 14.0f, true);
}

bool __WIDGET_CLASS__::onPointer(const nuski::ui::PointerButtonEvent& event,
                                 nuski::ui::UiContext&) {
    if (!states.enabled || event.button != nuski::window::MouseButton::Left) {
        return false;
    }
    if (event.pressed) {
        states.pressed = nuski::ui::contains(bounds, event.x, event.y);
        return states.pressed;
    }
    const bool wasPressed = states.pressed;
    states.pressed = false;
    if (wasPressed && nuski::ui::contains(bounds, event.x, event.y)) {
        activated.emit();
    }
    return wasPressed;
}

} // namespace app
