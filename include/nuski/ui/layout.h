// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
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
    gfx::EdgeInsets insets{};
    Align align{Align::Stretch};
    Justify justify{Justify::Start};
    bool wrap{};
    SizeF measure(float, float) override;
    void arrange(RectF) override;
private:
    friend class UiContext;
    std::uint64_t reuseArrangeEpoch_{};
};

class FlowBox : public Widget {
public:
    explicit FlowBox(float rowGap = 0.f, float columnGap = 0.f)
        : rowGap(rowGap), columnGap(columnGap) {}
    float rowGap, columnGap;
    SizeF measure(float, float) override;
    void arrange(RectF) override;

private:
    SizeF layoutRows(RectF box, bool place);
};

struct GridTrack {
    enum class Kind { Fixed, Auto, Fr, MinMax };
    Kind kind{Kind::Fr};
    float units{1.f};
    float minPx{0.f};
    float maxVal{0.f};
    bool maxIsFr{false};

    static GridTrack fixed(float px) { return {Kind::Fixed, px, px, px, false}; }
    static GridTrack automatic() { return {Kind::Auto, 0.f, 0.f, 0.f, false}; }
    static GridTrack fr(float units = 1.f) { return {Kind::Fr, units, 0.f, units, true}; }
    static GridTrack MinMax(float minPx, float maxFrOrPx, bool maxIsFr = false) {
        return {Kind::MinMax, maxFrOrPx, minPx, maxFrOrPx, maxIsFr};
    }
    static GridTrack minMax(float minPx, float maxFrOrPx, bool maxIsFr = false) {
        return MinMax(minPx, maxFrOrPx, maxIsFr);
    }
};

struct GridPlacement {
    std::optional<std::size_t> row{};
    std::optional<std::size_t> col{};
    std::size_t rowSpan{1};
    std::size_t colSpan{1};
    std::string areaName{};
};

class GridBox : public Widget {
public:
    explicit GridBox(std::vector<GridTrack> columns, float gap = 0);
    GridBox(std::vector<GridTrack> columns, std::vector<GridTrack> rows,
            float rowGap = 0, float colGap = 0);

    float gap{0.f};
    std::optional<float> rowGap{};
    std::optional<float> colGap{};

    void setColumns(std::vector<GridTrack> columns);
    void setRows(std::vector<GridTrack> rows);
    const std::vector<GridTrack>& columns() const noexcept { return columns_; }
    const std::vector<GridTrack>& rows() const noexcept { return rows_; }

    void setAreas(std::vector<std::string> areas);
    void setPlacement(const Widget& child, GridPlacement placement);
    void clearPlacement(const Widget& child);
    std::optional<GridPlacement> placement(const Widget& child) const;

    void setImplicitRowTrack(GridTrack track);
    void setImplicitColTrack(GridTrack track);

    const std::vector<float>& columnWidths() const noexcept { return widths_; }
    const std::vector<float>& rowHeights() const noexcept { return heights_; }

    SizeF measure(float, float) override;
    void arrange(RectF) override;

private:
    struct AreaRect {
        std::size_t row{};
        std::size_t col{};
        std::size_t rowSpan{1};
        std::size_t colSpan{1};
    };
    struct PlacedItem {
        Widget* widget{};
        std::size_t row{};
        std::size_t col{};
        std::size_t rowSpan{1};
        std::size_t colSpan{1};
    };

    float effectiveRowGap() const noexcept { return rowGap.value_or(gap); }
    float effectiveColGap() const noexcept { return colGap.value_or(gap); }
    bool versionsMatch() const noexcept;
    bool metricsMatch(float w, float h) const noexcept;
    bool tracksValid(float w, float h) const noexcept;
    void buildPlacementGrid();
    void sizeColumnTracks(float w, float h, float colGapPx);
    void sizeRowTracks(float h, float rowGapPx, float colGapPx);

    std::vector<GridTrack> columns_;
    std::vector<GridTrack> rows_;
    GridTrack implicitCol_{GridTrack::automatic()};
    GridTrack implicitRow_{GridTrack::automatic()};
    std::unordered_map<std::string, AreaRect> areas_;
    std::size_t areaRows_{0};
    std::size_t areaCols_{0};
    std::unordered_map<NodeId, GridPlacement> placements_;

    std::vector<GridTrack> resolvedCols_;
    std::vector<GridTrack> resolvedRows_;
    std::vector<float> widths_, heights_;
    std::vector<PlacedItem> items_;

    std::uint64_t configVersion_{1};
    std::uint64_t trackConfigVersion_{0};
    std::uint64_t trackEpoch_{};
    std::uint64_t trackVersion_{};
    LayoutDirection trackDirection_{LayoutDirection::Ltr};
    float trackW_{-1}, trackH_{-1}, trackRowGap_{-1}, trackColGap_{-1};
};

struct ContainerBreakpoint {
    float minWidth{0.f};
    float minHeight{0.f};
    float maxWidth{std::numeric_limits<float>::infinity()};
    float maxHeight{std::numeric_limits<float>::infinity()};
    std::size_t childIndex{0};
    std::string name{};

    [[nodiscard]] bool matches(float availW, float availH) const noexcept;
};

// Non-cyclic container query: resolves breakpoints strictly from definite parent
// availW/availH constraints, never from measured child content dimensions.
class ContainerQueryBox : public Widget {
public:
    ContainerQueryBox() = default;

    std::function<void(float availW, float availH)> onBreakpoint;
    std::function<std::size_t(float availW, float availH)> selector;

    Widget& addBreakpoint(float minWidth, std::unique_ptr<Widget> child,
                          float minHeight = 0.f, std::string name = {});
    Widget& addBreakpoint(ContainerBreakpoint rule, std::unique_ptr<Widget> child);
    void setBreakpoints(std::vector<ContainerBreakpoint> rules);

    [[nodiscard]] std::size_t activeIndex() const noexcept { return activeIndex_; }
    [[nodiscard]] std::string_view activeBreakpointName() const noexcept { return activeName_; }
    [[nodiscard]] SizeF lastConstraint() const noexcept { return lastConstraint_; }

    SizeF measure(float availW, float availH) override;
    void arrange(RectF box) override;

private:
    void evaluateConstraint(float availW, float availH);
    std::pair<std::size_t, std::string> resolveSelection(float availW, float availH) const;
    void syncVisibility();

    std::vector<ContainerBreakpoint> breakpoints_;
    std::size_t activeIndex_{0};
    std::string activeName_;
    SizeF lastConstraint_{-1.f, -1.f};
    bool hasConstraint_{false};
    bool evaluating_{false};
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
    Widget& push(std::unique_ptr<Widget>, UiContext&, std::optional<RectF> anchor = {},
                 WeakRef<Widget> interactiveHeader = {});
    Widget* top() const;
    bool close(UiContext&);
    Widget* focusScope() override;
    Widget* hitTest(float, float) override;
    void arrange(RectF) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    static OverlayStack* ancestor(Widget&);

protected:
    void paintChildren(Painter&, UiContext&) override;

private:
    friend class ModalDialog;
    bool hostsWindowContent(const Widget&) const;
    struct Layer {
        WeakRef<Widget> widget, previous, interactiveHeader;
        std::optional<RectF> anchor;
    };
    WeakRef<Widget> returnFocus(UiContext&, WeakRef<Widget> header);
    void dismissThrough(UiContext&, std::size_t index, bool restoreFocus);
    Widget* headerAt(float x, float y) const;
    WeakRef<Widget> hoveredHeader_;
    std::vector<Layer> layers_;
};
} // namespace nuski::ui
