// SPDX-License-Identifier: MIT-0
#pragma once

#include <nuski/core/signal.h>
#include <nuski/ui/widget.h>

#include <string>

namespace app {

class __WIDGET_CLASS__ : public nuski::ui::Widget {
public:
    explicit __WIDGET_CLASS__(std::string accessibleName = {});

    nuski::Signal<> activated;

    nuski::ui::SizeF measure(float availW, float availH) override;
    void arrange(nuski::ui::RectF box) override;
    void paint(nuski::ui::Painter& painter, nuski::ui::UiContext& context) override;
    bool onPointer(const nuski::ui::PointerButtonEvent& event,
                   nuski::ui::UiContext& context) override;
};

} // namespace app
