// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/richtext/layout.h>
#include <nuski/ui/widget.h>
#include <nuski/ui/text_input.h>

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::richtext {

struct SpellRange {
    std::size_t start{}, length{}; // UTF-8 bytes within a text block.
    bool operator==(const SpellRange&) const = default;
};

class SpellChecker {
public:
    virtual ~SpellChecker() = default;
    virtual std::vector<SpellRange> checkBlock(std::string_view) = 0;
    virtual std::vector<std::string> suggestions(std::string_view) = 0;
    virtual void addWord(std::string_view) = 0;
};

// Applied to both paste formats before built-in validation. Clear blocks to veto.
using PasteSanitizer = std::function<void(RichDocument&)>;

class RichTextEditor : public ui::Widget, public ui::TextInputTarget {
public:
    explicit RichTextEditor(RichDocument document = {}, gfx::DocumentImageCache* images = nullptr);
    ~RichTextEditor() override;
    void setDocument(RichDocument);
    const RichDocument& document() const;
    void setPlainText(std::string_view);
    std::string plainText() const;
    void setPlainTextMode(bool);
    bool plainTextMode() const;

    DocPos caret() const;
    DocPos anchor() const;
    bool hasSelection() const;
    void setCaret(DocPos, bool extend = false);
    void setSelection(DocPos anchor, DocPos caret);
    void selectAll();
    std::string selectedPlainText() const;
    const InlineStyle& typingStyle() const;

    // Nested groups publish a single edit at the outermost endTransaction().
    void beginTransaction();
    void endTransaction();
    bool canUndo() const;
    bool canRedo() const;
    // Storage charged to the shared undo and redo budget.
    std::size_t historyBytes() const noexcept;
    bool undo();
    bool redo();

    void toggleBold();
    void toggleItalic();
    void toggleUnderline();
    void toggleStrike();
    void setTextColor(std::optional<Color>);
    void setBackgroundColor(std::optional<Color>);
    void setFontSize(float);
    void setFontFamily(std::string);
    void setAlignment(TextAlign);
    void setHeadingLevel(int);
    void toggleList(ListMarker);
    void indent();
    void outdent();
    void toggleBlockquote();
    void insertHorizontalRule();
    void insertLink(std::string href, std::optional<std::string> label = {});
    void removeLink();
    void clearFormatting();
    void insertImage(std::string imageKey, std::string altText = {}, float w = 0, float h = 0);
    const std::set<std::string>& referencedImageKeys() const;
    void setImageCache(gfx::DocumentImageCache*);

    bool insertTable(std::size_t rows, std::size_t cols);
    bool insertTableRow(bool after = true);
    bool deleteTableRow();
    bool insertTableColumn(bool after = true);
    bool deleteTableColumn();
    bool isProtectedTableAt(DocPos) const;

    void setPasteSanitizer(PasteSanitizer);
    bool pastePlain(std::string_view);
    bool pasteRich(RichDocument);
    void copy(ui::UiContext&) const;
    void cut(ui::UiContext&);
    void paste(ui::UiContext&);

    // The checker and image cache are borrowed and must outlive their attachment.
    void setSpellChecker(SpellChecker*);
    void recheckSpell();
    std::optional<SpellRange> spellErrorAt(DocPos) const;
    std::vector<std::string> spellSuggestionsAt(DocPos) const;
    bool replaceSpellRange(std::size_t blockIndex, SpellRange, std::string_view replacement);

    Signal<> documentChanged, selectionChanged, formattingChanged;
    Signal<std::string> linkActivated;
    Signal<gfx::PointF, DocPos> contextMenuRequested;

    const RichLayout& layout() const;
    gfx::PointF scrollOffset() const;
    std::uint32_t semanticActions() const override;
    std::optional<ui::A11yTextInfo> semanticTextInfo() const override;
    void paint(gfx::Painter&, ui::UiContext&) override;
    window::CursorShape cursorShape() const override;
    bool onPointer(const window::PointerButtonEvent&, ui::UiContext&) override;
    bool onMove(const window::PointerMoveEvent&, ui::UiContext&) override;
    bool onScroll(const window::ScrollEvent&, ui::UiContext&) override;
    bool canConsumeScroll(float dx, float dy) const override;
    bool onKey(const window::KeyEvent&, ui::UiContext&) override;
    bool onText(const window::TextInputEvent&, ui::UiContext&) override;
    bool onPreedit(const window::ImePreeditEvent&, ui::UiContext&) override;
    void onCancel() override;
    void onFocus(bool focused) override;

private:
    ui::TextInputDocument textInputDocument() const override;
    bool setTextInputSelection(std::size_t anchor, std::size_t cursor) override;
    bool applyTextInput(const window::TextInputEdit&, ui::UiContext&) override;
    bool applyNativeEdit(const window::TextInputEdit&, ui::UiContext&);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace nuski::richtext
