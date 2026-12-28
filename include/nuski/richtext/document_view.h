// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/richtext/layout.h>
#include <nuski/ui/widget.h>

#include <optional>

namespace nuski::richtext {

class DocumentView : public ui::Widget {
public:
    explicit DocumentView(RichDocument document = {}, gfx::DocumentImageCache* images = nullptr);
    void setDocument(RichDocument);
    // Reflow the same logical content without restarting selection, drag or search.
    void updateDocument(RichDocument);
    const RichDocument& document() const { return document_; }
    // Non-owning. Call again after loading images to refresh intrinsic sizes.
    void setImageCache(gfx::DocumentImageCache*);
    void setZoom(float);
    float zoom() const { return zoom_; }
    const RichLayout& layout() const { return layout_; }
    gfx::PointF scrollOffset() const { return offset_; }
    // Restore an absolute offset in unzoomed layout units, clamped at layout time.
    void setScrollOffset(gfx::PointF);
    // Align a top-level document().blocks entry to the viewport on each reflow
    // until the next scroll, find navigation or replacement. Invalid indices
    // return false without changing the view. Both setters work before paint.
    bool scrollToBlock(std::size_t index);
    std::string selectedPlainText() const;
    void selectAll();
    void setFindQuery(std::string query);
    bool nextFindMatch();
    bool prevFindMatch();
    const auto& findMatches() const { return matches_; }

    Signal<std::string> linkHovered, linkActivated;

    void paint(gfx::Painter&, ui::UiContext&) override;
    window::CursorShape cursorShape() const override;
    bool onPointer(const window::PointerButtonEvent&, ui::UiContext&) override;
    bool onMove(const window::PointerMoveEvent&, ui::UiContext&) override;
    bool onScroll(const window::ScrollEvent&, ui::UiContext&) override;
    bool canConsumeScroll(float dx, float dy) const override;
    bool onKey(const window::KeyEvent&, ui::UiContext&) override;
    void onCancel() override;
    void onFocus(bool focused) override;

protected:
    void updateDocumentWithoutRepaint(RichDocument);

private:
    friend class RichTextEditor;
    struct ScrollAnchor {
        DocPos position;
        double dy;
    };
    std::optional<ScrollAnchor> captureAnchor() const;
    void restoreAnchor(const std::optional<ScrollAnchor>&);
    void invalidateEdit(std::optional<std::size_t> block);
    void refreshMatches();
    bool layoutCurrent(ui::UiContext&, float width, float scale) const;
    std::optional<std::size_t> dirtyBlock_;
    detail::VerticalIndex matchIndex_;
    std::uint64_t imageRevision_{};
    const gfx::FontCollection* fonts_{};
    const gfx::FontCollection* mono_{};
    RichDocument document_;
    RichLayout layout_;
    std::shared_ptr<detail::RichLayoutCache> layoutCache_;
    gfx::DocumentImageCache* images_{};
    float zoom_{1}, width_{}, scale_{};
    std::uint64_t fontRevision_{}, monoRevision_{};
    gfx::PointF offset_{};
    std::optional<std::size_t> targetBlock_;
    std::optional<gfx::PointF> pendingOffset_;
    DocPos anchor_{}, caret_{};
    std::string pressedLink_, hoverLink_, query_;
    std::vector<FindMatch> matches_;
    std::size_t current_{};
    bool reveal_{}, wordSelected_{}, pendingSelectAll_{};

    void ensureLayout(ui::UiContext&);
    void selectWord(DocPos);
    gfx::PointF boundedOffset(gfx::PointF) const;
    bool scrollKey(window::Key);
    void restorePosition();
    void revealMatch();
    gfx::PointF local(float x, float y) const;
    void hover(std::string);
};

} // namespace nuski::richtext
