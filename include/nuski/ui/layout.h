#pragma once
#include <nuski/ui/ui_context.h>

namespace nuski::ui {
enum class Direction { Row, Column };
enum class Align { Start, Center, End, Stretch };
enum class Justify { Start, Center, End, SpaceBetween };

class FlexBox : public Widget {
public:
    explicit FlexBox(Direction direction = Direction::Row, float gap = 0, float padding = 0)
        : direction(direction), gap(gap), padding(padding) {}
    Direction direction;
    float gap, padding;
    Align align{Align::Stretch};
    Justify justify{Justify::Start};
    bool wrap{};
    SizeF measure(float, float) override;
    void arrange(RectF) override;
};

struct GridTrack {
    enum class Kind { Fixed, Auto, Fr };
    Kind kind;
    float units;
    static GridTrack fixed(float px) { return {Kind::Fixed, px}; }
    static GridTrack automatic() { return {Kind::Auto, 0}; }
    static GridTrack fr(float units = 1) { return {Kind::Fr, units}; }
};

class GridBox : public Widget {
public:
    explicit GridBox(std::vector<GridTrack> columns, float gap = 0);
    float gap;
    SizeF measure(float, float) override;
    void arrange(RectF) override;

private:
    void measureColumns(float w, float h);
    std::vector<GridTrack> columns_;
    std::vector<float> widths_, heights_;
    std::vector<Widget*> cells_;
};

class StackBox : public Widget {
public:
    size_t active{};
    SizeF measure(float, float) override;
    void arrange(RectF) override;

private:
    void sync();
};

// Ordinary children form the base. A missing anchor centers a modal layer.
// Popups prefer the lower edge of their anchor and flip above when needed.
class OverlayStack : public Widget {
public:
    Widget& push(std::unique_ptr<Widget>, UiContext&, std::optional<RectF> anchor = {});
    Widget* top() const;
    bool close(UiContext&);
    Widget* focusScope() override;
    Widget* hitTest(float, float) override;
    void arrange(RectF) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    static OverlayStack* ancestor(Widget&);

protected:
    void paintChildren(Painter&, UiContext&) override;

private:
    struct Layer {
        WeakRef<Widget> widget, previous;
        std::optional<RectF> anchor;
    };
    std::vector<Layer> layers_;
};
} // namespace nuski::ui
