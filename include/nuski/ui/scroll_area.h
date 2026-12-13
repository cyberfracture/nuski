#pragma once
#include <nuski/ui/ui_context.h>

namespace nuski::ui {
// One vertically scrolling content widget. Positive deltaY advances down the page.
class ScrollArea : public Widget {
public:
    ScrollArea();
    bool overlayScrollbar{};
    float offset() const { return offset_; }
    float maximum() const { return std::max(0.f, extent_ - bounds.height); }
    bool scrollTo(float);
    RectF handle() const;
    SizeF measure(float, float) override;
    void arrange(RectF) override;
    Widget* hitTest(float, float) override;
    bool onScroll(const ScrollEvent&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    void onCancel() override;

protected:
    static constexpr float gutter = 10;
    virtual float contentHeight(float width, float height);
    void paintForeground(Painter&, UiContext&) override;
    bool tracking_{};

private:
    void placeContent();
    float extent_{}, offset_{}, grab_{};
};
} // namespace nuski::ui
