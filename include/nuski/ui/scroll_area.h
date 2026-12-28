// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/ui_context.h>

namespace nuski::ui {
// Vertically and optionally horizontally scrolling content viewport.
// Positive deltaY advances down the page; positive deltaX advances right.
class ScrollArea : public Widget {
public:
    enum class ScrollPolicy { Never, Auto, Always };

    ScrollArea();
    bool overlayScrollbar{};
    ScrollPolicy verticalPolicy{ScrollPolicy::Auto};
    ScrollPolicy horizontalPolicy{ScrollPolicy::Never};

    float offset() const { return float(offsetExact_); }
    float offsetX() const { return float(offsetXExact_); }
    float maximum() const;
    float maximumX() const;
    bool scrollTo(float);
    bool scrollToX(float);
    RectF handle() const;
    RectF handleX() const;

    SizeF measure(float, float) override;
    void arrange(RectF) override;
    Widget* hitTest(float, float) override;
    bool onScroll(const ScrollEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    bool canConsumeScroll(float dx, float dy) const override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    void onCancel() override;

protected:
    static constexpr float gutter = 10;
    virtual float contentHeight(float width, float height);
    virtual float contentWidth(float width, float height);
    void paintForeground(Painter&, UiContext&) override;
    bool tracking_{};

private:
    friend class VirtualList;
    friend class ItemBinding;
    double maximumExact() const;
    double maximumXExact() const;
    bool scrollExact(double);
    bool scrollXExact(double);
    float viewportWidth() const;
    float viewportHeight() const;
    float trackWidth() const;
    float trackHeight() const;
    bool stopTracking() noexcept;
    bool barsVisible(const UiContext& c) const;
    void measureExtents(float width, float height);
    void placeContent();
    double extent_{}, offsetExact_{}, offsetXExact_{};
    float extentX_{}, grab_{}, grabX_{};
    double measuredHeight_{};
    float reserveV_{}, reserveH_{};
    bool trackingX_{};
};
} // namespace nuski::ui
