// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/ui_context.h>
#include <nuski/ui/text_input.h>

#include <deque>
#include <memory>
#include <span>
#include <utility>

namespace nuski::ui {
class GapBuffer {
public:
    size_t size() const { return bytes_.size() - (end_ - start_); }
    std::string str() const;
    void replace(size_t at, size_t count, std::string_view text);
    void insert(size_t at, std::string_view text) { replace(at, 0, text); }
    void erase(size_t at, size_t count) { replace(at, count, {}); }

private:
    friend class LineEdit;
    bool matches(std::string_view text) const noexcept;
    void moveGap(size_t at);
    std::vector<char> bytes_;
    size_t start_{}, end_{};
};

class LineEdit : public Widget, public TextInputTarget {
public:
    explicit LineEdit(std::string text = {});
    ~LineEdit() override;
    const std::string& text() const { return value; }
    void setText(std::string);
    void insert(std::string_view);
    size_t cursor() const { return cursor_; }
    size_t anchor() const { return anchor_; }
    gfx::CaretAffinity caretAffinity() const noexcept { return affinity_; }
    void select(size_t anchor, size_t cursor);
    std::string selectedText() const;
    const std::string& preedit() const { return preedit_; }
    std::string placeholder;
    gfx::BidiDirection baseDirection{gfx::BidiDirection::Auto};
    // Square field chrome and 13 px type for dense desktop forms (25 px minimum height).
    bool compact{};
    SizeF measure(float, float) override;
    // Height of all visual lines at the current arranged width, including field padding.
    float contentHeight(UiContext&) const;
    bool clearable{};
    bool readOnly{false};
    bool passwordMode{false};
    bool monospace{false};
    bool wordWrap{false};
    void setLeadingMask(std::string baseKey, IconMask::Provider provider);
    window::CursorShape cursorShape() const override;
    Signal<> enterPressed, escapePressed;
    Signal<std::string> changed;
    bool canUndo() const noexcept;
    bool canRedo() const noexcept;
    void undo();
    void redo();
    void paint(Painter&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    void onCancel() override;
    bool onScroll(const ScrollEvent&, UiContext&) override;
    bool canConsumeScroll(float dx, float dy) const override;
    bool onText(const window::TextInputEvent&, UiContext&) override;
    bool onPreedit(const window::ImePreeditEvent&, UiContext&) override;
    void onFocus(bool) override;
    bool showFocusRing(const UiContext&) const override;

    struct VisualLine {
        size_t logicalStart{}, start{}, end{};
        bool final{true};
    };

protected:
    LineEdit(std::string text, bool multiline);

private:
    friend class UiContext;
    struct Edit {
        size_t start, anchor, cursor;
        std::string removed, added;
        Clock::Time time{};
        bool hasTime{};
        bool coalesceable{};
        bool keepSelection{};
    };
    GapBuffer buffer_;
    TextInputDocument textInputDocument() const override;
    bool setTextInputSelection(std::size_t anchor, std::size_t cursor) override;
    bool applyTextInput(const window::TextInputEdit&, UiContext&) override;
    bool applyNativeEdit(const window::TextInputEdit&, UiContext&);
    bool commitTextInput(const window::TextInputEdit&, window::TextInputRange&, UiContext&);
    void updatePreview(const window::ImePreeditEvent&, window::TextInputRange, bool hideCursor);
    std::uint64_t textRevision_{};
    window::TextInputRange previewRange_{};
    bool hidePreviewCursor_{};
    struct VisualLayout;
    mutable std::unique_ptr<VisualLayout> layout_;
    std::deque<Edit> undo_, redo_;
    std::size_t undoBytes_{0};
    size_t anchor_{}, cursor_{}, preeditCursor_{};
    gfx::CaretAffinity affinity_{gfx::CaretAffinity::Downstream};
    std::string preedit_;
    bool multiline_, reveal_{true};
    IconMask leading_;
    bool overClear_{}, clearPressed_{}, dragSelect_{};
    float scrollX_{}, scrollY_{};

    bool hasClear() const;
    RectF clearBounds() const;
    RectF textBounds() const;
    void paintChrome(Painter&, UiContext&);
    void paintIcons(Painter&, UiContext&);
    void selectWithAffinity(size_t anchor, size_t cursor, gfx::CaretAffinity affinity,
                            UiContext* c = nullptr);
    void clearHistory() noexcept;
    void reconcileValue();
    void apply(size_t, size_t, std::string_view, size_t, size_t, UiContext* = nullptr);
    void undoWithContext(UiContext* c);
    void redoWithContext(UiContext* c);
    void pushUndo(Edit);
    void breakCoalesce();
    bool canCoalesce(size_t start, std::string_view input, UiContext*) const;
    void insertText(std::string_view, UiContext*);
    void eraseRange(size_t start, size_t end, size_t oldAnchor, size_t oldCursor, UiContext*);
    void erase(bool previous, UiContext*);
    void eraseWord(bool previous, UiContext*);
    bool command(const KeyEvent&, UiContext&);
    bool ctrlClipboard(const KeyEvent&, UiContext&);
    bool ctrlHistory(const KeyEvent&, UiContext&);
    bool ctrlNavigate(const KeyEvent&, UiContext&);
    bool ctrlEdit(const KeyEvent&, UiContext&);
    bool editKey(const KeyEvent&, UiContext&);
    bool navigate(const KeyEvent&, UiContext&);
    std::pair<size_t, size_t> activeSlice(UiContext&) const;
    size_t lineBoundary(bool home, UiContext&) const;
    bool verticalKey(const KeyEvent&, UiContext&);
    size_t stepVisualHorizontal(int visualDelta, UiContext&, gfx::CaretAffinity&) const;
    size_t collapseVisualSelection(int visualDelta, UiContext&, gfx::CaretAffinity&) const;
    void selectAtPointer(const PointerButtonEvent&, UiContext&);
    int pageLines() const;
    std::pair<size_t, gfx::CaretAffinity> moveVertical(int lineDelta, UiContext&) const;
    std::pair<size_t, gfx::CaretAffinity> moveVisualVertical(int lineDelta, UiContext&) const;
    bool useWrap() const noexcept;
    const gfx::FontCollection& textFonts(UiContext&) const;
    std::span<const VisualLine> visualLines(UiContext&) const;
    std::span<const VisualLine> visualLinesReconciled(UiContext&) const;
    size_t visualLineIndex(std::span<const VisualLine>, size_t pos) const;
    void clearPreview(bool beforeCommit = false);
    std::string_view displayText() const;
    size_t displayCursor() const;
    size_t documentOffset(size_t displayOffset) const;
    const gfx::ShapedRun& shapeLineCached(std::string_view, UiContext&, size_t& glyphBytes) const;
    float lineAlignOffset(const gfx::ShapedRun&, float availWidth, float scale) const noexcept;
    std::pair<size_t, gfx::CaretAffinity> hitRangeStop(size_t start, size_t end, float x,
                                                        UiContext&) const;
    std::pair<size_t, gfx::CaretAffinity> hitLineStop(size_t start, float x, UiContext&) const;
    std::pair<size_t, gfx::CaretAffinity> hitStop(float x, float y, UiContext&) const;
    struct CaretMetrics { float x, runWidth; };
    CaretMetrics caretMetrics(size_t start, size_t end, UiContext&) const;
    size_t toDisplayOffset(std::string_view line, size_t relByte, size_t glyphBytes) const;
    size_t fromDisplayOffset(std::string_view line, size_t dispByte, size_t glyphBytes) const;
    size_t updateViewport(UiContext&, RectF, std::span<const VisualLine>, bool syncIme);
    void positionCaret(UiContext&, RectF, size_t rowIndex, const VisualLine& row);
    void syncIme(UiContext*);
    bool dense() const noexcept { return compact || compactMetrics(); }
    float typeSize() const noexcept { return dense() ? 13.f : 14.f; }
    float maxScroll(size_t rowCount) const;
    float maxScroll() const;
    float scrollGrab_{-1};
    bool scrollPointer(const PointerButtonEvent&);
    void scrollFromPointer(float y);
    GlyphSelection paintSelection(Painter&, UiContext&, RectF, float lineOriginX,
                                  const gfx::ShapedRun&, size_t start, std::string_view line,
                                  size_t glyphBytes);
    void paintCaret(Painter&, UiContext&, RectF, float lineOriginX, const gfx::ShapedRun&,
                    size_t relCursor, std::string_view line, size_t glyphBytes);
    void underlinePreview(Painter&, UiContext&, RectF, float, const gfx::ShapedRun&, const VisualLine&);
    void paintLine(Painter&, UiContext&, RectF, const VisualLine&, bool hasCaret);
    void paintPlaceholder(Painter&, UiContext&, RectF);
};

class TextEdit : public LineEdit {
public:
    explicit TextEdit(std::string text = {}) : LineEdit(std::move(text), true) {}
};
} // namespace nuski::ui
