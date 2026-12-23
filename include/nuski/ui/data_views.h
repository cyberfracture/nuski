// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/icons.h>
#include <nuski/ui/selection_model.h>
#include <nuski/ui/ui_context.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nuski::ui {

enum class SortOrder { None, Ascending, Descending };

struct ColumnState {
    std::string key;
    float width{};
    bool visible{true};
};

struct CellPaintContext {
    Painter& painter;
    UiContext& ctx;
    std::size_t row, col;
    RectF bounds;
    bool selected, hovered, focused;
    std::string_view text;
};

struct CellHitRegion {
    std::string id;
    RectF bounds;
    std::string tooltip{};
    window::CursorShape cursor{window::CursorShape::Pointer};
};

struct TreeRowMeta {
    std::size_t depth{};
    bool hasChildren{};
    bool expanded{};
};

class TableView : public Widget {
public:
    struct Column {
        std::string key;
        std::string title;
        float width{140.f};
        float minWidth{60.f};
        bool sortable{true};
        bool resizable{true};
        bool visible{true};
    };

    using ColumnState = ui::ColumnState;
    using CellPaintContext = ui::CellPaintContext;
    using CellHitRegion = ui::CellHitRegion;
    using TreeRowMeta = ui::TreeRowMeta;
    using CellDelegate = std::function<void(const CellPaintContext&)>;
    // Regions use the same absolute logical coordinates as the delegate.
    using CellHitProvider = std::function<std::vector<CellHitRegion>(std::size_t row,
                                                                   std::size_t col, RectF bounds)>;
    using RowMetaProvider = std::function<TreeRowMeta(std::size_t row)>;
    using CellProvider = std::function<std::string(std::size_t row, std::size_t col)>;
    using RowKeyProvider = std::function<std::string(std::size_t row)>;

    static constexpr float kHeaderHeight = 34.f;
    static constexpr float kRowHeight = 32.f;
    static constexpr float kResizeHandleHalfWidth = 12.f;
    static constexpr float kResizeHandleWidth = kResizeHandleHalfWidth * 2.f;
    static constexpr std::size_t kNone = std::string::npos;

    TableView();

    void setColumns(std::vector<Column> columns);
    const std::vector<Column>& columns() const noexcept { return columns_; }

    std::vector<ColumnState> saveColumnState() const;
    void restoreColumnState(const std::vector<ColumnState>& state);
    void setRowHeight(float height);
    float rowHeight() const noexcept { return rowHeight_; }
    void setCellDelegate(CellDelegate delegate);
    void setCellHitProvider(CellHitProvider provider);
    void setRowMetaProvider(RowMetaProvider provider);
    void setTreeColumn(std::size_t col);
    RectF chevronBounds(std::size_t row) const;

    void setVirtualModel(std::size_t rowCount, CellProvider provider);
    void setRows(std::vector<std::vector<std::string>> rows);
    void setRowKeyProvider(RowKeyProvider provider);
    std::string rowKey(std::size_t row) const;
    std::size_t rowCount() const noexcept { return rowCount_; }
    std::uint64_t modelRevision() const noexcept { return modelRevision_; }

    // Selection uses the row key provider or decimal row indices when absent.
    void setSelectionMode(SelectionMode mode);
    SelectionMode selectionMode() const noexcept { return mode_; }
    KeyedSelectionModel& selectionModel() noexcept { return selection_; }
    const KeyedSelectionModel& selectionModel() const noexcept { return selection_; }
    bool isRowSelected(std::size_t row) const;
    std::size_t selectedRow() const noexcept { return selectedRow_; }
    void selectRow(std::size_t row);
    void clearSelection();

    std::size_t sortColumn() const noexcept { return sortColumn_; }
    SortOrder sortOrder() const noexcept { return sortOrder_; }
    void setSort(std::size_t col, SortOrder order);

    float scrollX() const noexcept { return scrollX_; }
    float scrollY() const noexcept { return scrollY_; }
    float maxScrollX() const noexcept;
    float maxScrollY() const noexcept;
    void scrollTo(float x, float y);

    std::pair<std::size_t, std::size_t> visibleRowRange() const noexcept;
    std::pair<std::size_t, std::size_t> visibleColumnRange() const noexcept;
    float columnOffset(std::size_t col) const noexcept;
    float totalWidth() const noexcept;
    float totalHeight() const noexcept;
    RectF headerCellBounds(std::size_t col) const noexcept;
    RectF resizeHandleBounds(std::size_t col) const noexcept;
    RectF rowBounds(std::size_t row) const noexcept;

    Signal<std::size_t, SortOrder> sortChanged;
    Signal<std::size_t> selectionChanged;
    Signal<std::size_t> rowActivated;
    Signal<std::size_t, std::size_t, std::string> cellRegionClicked;
    Signal<std::size_t, bool> rowExpandedChanged;
    Signal<std::size_t, float, float> rowContextMenuRequested;

    SizeF measure(float availW, float availH) override;
    void arrange(RectF box) override;
    window::CursorShape cursorShape() const override;
    void paint(Painter& p, UiContext& c) override;
    bool onPointer(const PointerButtonEvent& e, UiContext& c) override;
    bool onMove(const PointerMoveEvent& e, UiContext& c) override;
    bool onScroll(const ScrollEvent& e, UiContext& c) override;
    bool canConsumeScroll(float dx, float dy) const override;
    bool onKey(const KeyEvent& e, UiContext& c) override;
    void onCancel() override;

protected:
    void paintForeground(Painter& p, UiContext& c) override;

private:
    void rebuildOffsets();
    void clampScroll();
    void revealRow(std::size_t row);
    void syncValueString();
    std::size_t pageRowCount() const noexcept;
    std::size_t resizeHandleAt(float x, float y) const noexcept;
    std::size_t headerColumnAt(float x, float y) const noexcept;
    std::size_t rowAt(float x, float y) const noexcept;
    void toggleHeaderSort(std::size_t col);
    void paintHeader(Painter& p, UiContext& c);
    void paintHeaderCell(Painter& p, UiContext& c, std::size_t col);
    bool fetchCellText(std::size_t row, std::size_t col, std::string& out);
    void paintBody(Painter& p, UiContext& c);
    bool paintRow(Painter& p, UiContext& c, std::size_t row, std::size_t colLo, std::size_t colHi);
    void paintScrollbars(Painter& p, UiContext& c) const;
    void selectBodyRow(std::size_t row, const PointerButtonEvent& e);
    bool handleBodyClick(const PointerButtonEvent& e);
    bool handleModifiedKey(const KeyEvent& e);
    bool navigateKey(const KeyEvent& e);
    void selectAllRows();
    bool handleTreeKey(Key key);
    void applySelection(std::size_t row, std::uint8_t mods);
    void selectSpan(std::size_t row);
    std::string selectionKey(std::size_t row) const;
    std::size_t findKey(std::string key, std::size_t hint) const;
    std::vector<std::string> orderedKeys(std::size_t first, std::size_t last) const;
    void modelChanged();
    void reconcileIndices();
    void reconcileOwnedKeys();
    void setSelectionRows(std::size_t anchor, std::size_t focus);
    void syncSelection();
    RectF cellBounds(std::size_t row, std::size_t col) const;
    RectF treeIndent(RectF cell, TreeRowMeta meta) const;
    bool paintCell(CellPaintContext cell);
    struct Hit {
        std::size_t col{kNone};
        CellHitRegion region{};
        std::optional<bool> expand{};
    };
    Hit cellHit(std::size_t row, std::size_t col, RectF cell, float x, float y) const;
    Hit hitAt(std::size_t row, float x, float y) const;
    bool updateRegionHover(Hit hit);
    std::string keyCellText(std::size_t row, std::size_t col) const;
    std::string contentRowKey(std::size_t row) const;

    std::vector<Column> columns_;
    std::vector<float> colOffsets_{0.f};
    std::vector<std::vector<std::string>> ownedRows_;
    std::unordered_map<std::size_t, std::uint64_t> paintedRowHashes_;
    SelectionMode mode_{SelectionMode::Single};
    KeyedSelectionModel selection_;
    std::size_t selectionHint_{kNone};
    std::size_t focusRow_{kNone};
    std::size_t anchorRow_{kNone};
    float rowHeight_{kRowHeight};
    CellDelegate delegate_;
    CellHitProvider hitProvider_;
    RowMetaProvider metaProvider_;
    std::size_t treeColumn_{};
    mutable std::optional<CellHitRegion> hoveredRegion_;
    IconMask chevronRightMask_, chevronDownMask_;
    CellProvider provider_;
    RowKeyProvider rowKeyProvider_;
    std::size_t rowCount_{0};
    std::uint64_t modelRevision_{0};
    std::size_t selectedRow_{kNone};
    std::size_t hoveredRow_{kNone};
    std::size_t hoveredHeader_{kNone};
    std::size_t sortColumn_{kNone};
    SortOrder sortOrder_{SortOrder::None};
    std::size_t resizingCol_{kNone};
    std::size_t hoverResizeCol_{kNone};
    float resizeStartX_{0.f};
    float resizeStartWidth_{0.f};
    float scrollX_{0.f};
    float scrollY_{0.f};
    IconMask sortAscMask_;
    IconMask sortDescMask_;
};

class TreeView : public Widget {
public:
    struct Node {
        std::string id;
        std::string label;
        std::string detail;
        std::vector<Node> children;
        bool expanded{false};
        std::string iconKey{};
        std::string badgeText{};
        bool badgeAccent{false};
        bool bold{false};
        bool draggable{false};
        bool droppable{false};
        bool separator{false};
    };

    struct FlatRow {
        std::string id;
        std::string label;
        std::string detail;
        std::size_t depth{0};
        bool hasChildren{false};
        bool expanded{false};
        std::size_t parentFlatIndex{std::string::npos};
        std::string iconKey{};
        std::string badgeText{};
        bool badgeAccent{false};
        bool bold{false};
        bool draggable{false};
        bool droppable{false};
        bool separator{false};
    };

    static constexpr float kRowHeight = 30.f;
    static constexpr float kIndentWidth = 20.f;
    static constexpr std::size_t kNone = std::string::npos;

    TreeView();

    using NodeIconProvider = std::function<gfx::MaskImage(std::string_view iconKey, unsigned px)>;
    void setNodeIconProvider(NodeIconProvider provider);
    void reconcileRoots(std::vector<Node> roots);
    void setRoots(std::vector<Node> roots);
    const std::vector<Node>& roots() const noexcept { return roots_; }
    const std::vector<FlatRow>& visibleRows() const noexcept { return flat_; }
    std::size_t visibleRowCount() const noexcept { return flat_.size(); }
    std::uint64_t modelRevision() const noexcept { return modelRevision_; }
    std::pair<std::size_t, std::size_t> visibleRange() const noexcept;

    bool setExpanded(std::string_view id, bool expanded);
    bool toggleExpanded(std::string_view id);
    bool isExpanded(std::string_view id) const noexcept;

    std::string_view selectedId() const noexcept { return selectedId_; }
    void selectId(std::string_view id);

    float scrollY() const noexcept { return scrollY_; }
    float maxScrollY() const noexcept;
    void scrollTo(float y);
    RectF rowBounds(std::size_t flatIndex) const noexcept;
    RectF chevronBounds(std::size_t flatIndex) const noexcept;

    Signal<std::string> selectionChanged;
    Signal<std::string> activated;
    Signal<std::string, float, float> contextMenuRequested;

    SizeF measure(float availW, float availH) override;
    void arrange(RectF box) override;
    window::CursorShape cursorShape() const override;
    void paint(Painter& p, UiContext& c) override;
    bool onPointer(const PointerButtonEvent& e, UiContext& c) override;
    bool onMove(const PointerMoveEvent& e, UiContext& c) override;
    bool onScroll(const ScrollEvent& e, UiContext& c) override;
    bool canConsumeScroll(float dx, float dy) const override;
    bool onKey(const KeyEvent& e, UiContext& c) override;
    void onCancel() override;

private:
    void rebuildFlat();
    void paintIcon(Painter& p, UiContext& c, std::string key, RectF box, Color fg);
    void flattenNodes(const std::vector<Node>& nodes, std::size_t depth, std::size_t parentIdx);
    void clampScroll();
    void revealIndex(std::size_t index);
    std::size_t findFlatIndex(std::string_view id) const noexcept;
    std::size_t rowAt(float x, float y) const noexcept;
    void selectFlatIndex(std::size_t index);
    void activateRow(const std::string& id, bool hasChildren);
    void paintRow(Painter& p, UiContext& c, std::size_t index);
    void paintIndentGuides(Painter& p, UiContext& c, const FlatRow& row, RectF box) const;
    bool selectFirstChild(std::size_t parent);
    bool handleHorizontalKey(Key key, std::size_t cur);
    bool handleVerticalKey(Key key, std::size_t cur);

    NodeIconProvider iconProvider_;
    std::unordered_map<std::string, std::shared_ptr<IconMask>> icons_;
    std::uint64_t iconRevision_{};
    std::vector<Node> roots_;
    std::vector<FlatRow> flat_;
    std::uint64_t modelRevision_{0};
    std::string selectedId_;
    std::size_t hoveredRow_{kNone};
    float scrollY_{0.f};
    IconMask chevronRightMask_;
    IconMask chevronDownMask_;
};

} // namespace nuski::ui
