// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/html/canonical_text.h>
#include <nuski/html/html_document.h>
#include <nuski/richtext/document_view.h>
#include <nuski/richtext/paginator.h>
#include <functional>
#include <set>

namespace nuski::html {

// The host resolves opaque capabilities and calls deliverImage on the UI thread.
// Copy the key before returning if the request completes asynchronously.
using HtmlImageProvider = std::function<void(std::uint64_t generation, std::string_view key)>;

class HtmlView : public richtext::DocumentView {
  public:
    HtmlView();
    ~HtmlView() override;
    void setHtml(std::string_view html);
    void setImageProvider(HtmlImageProvider provider);
    bool deliverImage(std::uint64_t generation, std::string_view key, gfx::Image image);
    std::uint64_t generation() const { return generation_; }
    // By default dark mode follows the theme surface.
    void setDarkMode(std::optional<bool> enabled);
    std::optional<CanonicalQuote> selectedCanonicalQuote() const;
    void paint(gfx::Painter&, ui::UiContext&) override;
    // Requires an attached UiContext and a registered PDF font.
    void exportToPdf(pdf::PdfDocument&, const richtext::PageOptions& options = {});

  private:
    using DocumentView::setDocument;
    using DocumentView::updateDocument;
    using DocumentView::setImageCache;
    gfx::DocumentImageCache images_;
    HtmlImageProvider provider_;
    std::set<std::string, std::less<>> keys_;
    std::uint64_t generation_{};
    HtmlDocument tree_;
    std::string html_;
    HtmlAppearance appearance_;
    std::optional<bool> dark_;
    float width_{};
    bool resizedImages_{};
    bool viewportDependent_{};
    void reload();
    void refresh(bool fromPaint = false);
    richtext::RichDocument renderDocument(float width, const HtmlAppearance& appearance);
};

} // namespace nuski::html
