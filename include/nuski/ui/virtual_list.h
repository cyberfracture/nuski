// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/scroll_area.h>

namespace nuski::ui {
class VirtualList : public ScrollArea {
public:
    enum class Mode { List, Compact, Cards };
    struct Item {
        std::string key, title, subtitle;
    };
    using Delegate = std::function<void(Painter&, UiContext&, RectF, const Item&, bool)>;
    explicit VirtualList(std::vector<Item> items = {});
    void setItems(std::vector<Item>);
    void spliceItems(std::size_t index, std::size_t eraseCount, std::vector<Item> inserted);
    void moveItem(std::size_t from, std::size_t to);
    void updateRange(std::size_t first, const std::vector<Item>& updated);
    void updateItem(std::size_t index, std::string title, std::string subtitle);
    const auto& items() const { return items_; }
    void setMode(Mode);
    Mode mode() const { return mode_; }
    static constexpr size_t none = std::string::npos;
    size_t currentIndex() const { return current_; }
    void select(size_t);
    void select(std::size_t index, bool reveal);
    void clearSelection();
    void revealItem(size_t index);
    RectF itemBounds(size_t) const;
    std::pair<std::size_t, std::size_t> visibleRange() const;
    std::string itemId(size_t) const;
    bool dragging() const { return dragging_; }
    size_t hoveredIndex() const { return hovered ? hoveredIndex_ : none; }
    size_t pressedIndex() const { return hovered ? drag_ : none; }
    window::CursorShape cursorShape() const override;
    size_t insertionIndex() const { return before_; }
    bool reorderable{true};
    float listStride{48}, compactStride{28}, cardStride{104}, cardMinWidth{180};
    Delegate paintItem;
    Signal<std::string> selectionChanged;
    Signal<std::string, bool> activated;
    Signal<> escaped;
    Signal<std::string, float, float> contextMenuRequested;
    // An empty beforeKey means append. The model owner applies the requested move.
    Signal<std::string, std::string> reorderRequested;
    void paint(Painter&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    bool onScroll(const ScrollEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    void onCancel() override;

protected:
    float contentHeight(float, float) override;

private:
    friend class ItemBinding;
    std::string desiredKey_, dragKey_;
    size_t locate(std::string_view key, size_t hint) const;
    void remapItems(std::string beforeKey, bool append);
    double itemTop(size_t index) const;
    std::vector<Item> items_;
    Mode mode_{Mode::List};
    size_t current_{none}, drag_{none}, before_{none}, hoveredIndex_{none};
    float startX_{}, startY_{};
    bool dragging_{};
    float stride() const;
    float cellWidth() const;
    size_t indexAt(float x, float y) const;
    void drop();
    void updateInsertion(float x, float y);
    void drawBackground(Painter&, UiContext&, RectF, size_t) const;
    void drawItem(Painter&, UiContext&, size_t);
    void drawDrag(Painter&, UiContext&);
    bool navigate(Key);
    bool initialSelection(Key);
};
} // namespace nuski::ui
