// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/html/html_view.h>
#include <nuski/ui/ui_context.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace nuski::html {
namespace {
void constrainImage(richtext::InlineSpan& span, float width, const gfx::DocumentImageCache::Entry& entry) {
    if (span.imgWidth > 0 || width <= 0) return;
    float natural =
        span.imgHeight > 0 ? span.imgHeight * float(entry.width) / float(entry.height) : float(entry.width);
    if (natural <= width) return;
    span.imgWidth = width;
    span.imgHeight = width * float(entry.height) / float(entry.width);
}

void fitImages(std::vector<richtext::Block>& blocks, float width, std::uint64_t generation,
               gfx::DocumentImageCache& images) {
    for (auto& b : blocks) {
        for (auto& span : b.spans) {
            if (!span.isImage) continue;
            if (auto entry = images.find(generation, span.imageKey)) constrainImage(span, width, *entry);
        }
        fitImages(b.children, width, generation, images);
        for (auto& row : b.table.rows)
            for (auto& c : row.cells) fitImages(c.blocks, width, generation, images);
    }
}

bool usesViewportPercent(const HtmlNode& node) {
    for (const auto& decl : node.style) {
        if (decl.property == "font-size") continue;
        if (decl.property == "width" && node.tag != "img") continue;
        if (decl.value.find('%') != std::string::npos) return true;
    }
    for (const auto& child : node.children)
        if (usesViewportPercent(child)) return true;
    return false;
}
} // namespace

HtmlView::HtmlView() {
    sensitiveData = true;
    setImageCache(&images_);
}

HtmlView::~HtmlView() { detachLifetime(); }

void HtmlView::setHtml(std::string_view html) {
    tree_ = parseHtmlFragment(html);
    html_ = tree_.truncated ? std::string{} : std::string(html);
    reload();
}

void HtmlView::setImageProvider(HtmlImageProvider provider) {
    provider_ = std::move(provider);
    reload();
}

void HtmlView::reload() {
    auto generation = ++generation_;
    keys_.clear();
    images_.clear();
    resizedImages_ = false;
    viewportDependent_ = usesViewportPercent(tree_.body);
    auto doc = renderDocument(width_, appearance_);
    std::vector<std::string> requests;
    for (auto entry : doc.textBlocks()) {
        for (auto& span : entry.block->spans) {
            if (span.isImage && allowedImageSource(span.imageKey) && keys_.insert(span.imageKey).second)
                requests.push_back(span.imageKey);
        }
    }
    auto provider = provider_;
    WeakRef<HtmlView> self(*this);
    setDocument(std::move(doc));
    if (!provider) return;
    for (auto& key : requests) {
        if (!self.alive() || generation_ != generation) break;
        provider(generation, key);
    }
}

bool HtmlView::deliverImage(std::uint64_t generation, std::string_view key, gfx::Image image) {
    if (generation != generation_ || !keys_.contains(key)) return false;
    if (!images_.insert(generation, key, image)) return false;
    resizedImages_ = true;
    if (contextPtr()) refresh();
    return true;
}

richtext::RichDocument HtmlView::renderDocument(float width, const HtmlAppearance& appearance) {
    auto doc = tree_.toRichDocument(appearance, width);
    doc.generation = generation_;
    if (images_.size()) fitImages(doc.blocks, width - 24, generation_, images_);
    return doc;
}

void HtmlView::refresh(bool fromPaint) {
    auto ctx = contextPtr();
    auto theme = ctx ? ctx->theme : appearance_.theme;
    bool dark = dark_.value_or(relativeLuminance(theme.surface) < .2);
    float width = bounds.width / zoom();
    const bool appearanceChanged =
        dark != appearance_.darkMode || std::memcmp(&appearance_.theme, &theme, sizeof(theme)) != 0;
    const bool needsWidthRebuild = width != width_ && (viewportDependent_ || images_.size() > 0);
    if (!appearanceChanged && !resizedImages_ && !needsWidthRebuild) return;
    width_ = width;
    appearance_ = {theme, dark};
    resizedImages_ = false;
    auto doc = renderDocument(width, appearance_);
    if (fromPaint) updateDocumentWithoutRepaint(std::move(doc));
    else updateDocument(std::move(doc));
}

void HtmlView::setDarkMode(std::optional<bool> enabled) {
    dark_ = enabled;
    refresh();
}

void HtmlView::paint(gfx::Painter& p, ui::UiContext& ctx) {
    WeakRef<HtmlView> self(*this);
    refresh(true);
    if (self.alive()) DocumentView::paint(p, ctx);
}

// RichDocument inserts separators for some wrappers that do not emit any
// canonical bytes. Never include text from a hidden or discarded subtree.
static void skipSeparators(std::string_view& text) {
    constexpr std::string_view spaces = " \n\r\t\f";
    while (!text.empty()) {
        text.remove_prefix(std::min(text.size(), text.find_first_not_of(spaces)));
        if (!text.starts_with("\xe2\x80\x8b")) return;
        text.remove_prefix(3);
    }
}

static bool sameContent(std::string_view a, std::string_view b) {
    for (;;) {
        skipSeparators(a);
        skipSeparators(b);
        if (a.empty() || b.empty()) return a.empty() && b.empty();
        if (a.front() != b.front()) return false;
        a.remove_prefix(1);
        b.remove_prefix(1);
    }
}

std::optional<CanonicalQuote> HtmlView::selectedCanonicalQuote() const {
    auto selected = selectedPlainText();
    if (selected.empty() || html_.empty()) return {};
    if (selected == value) {
        auto full = canonicalQuote(html_);
        if (!sameContent(full.text, selected)) return {};
        return full;
    }
    return canonicalQuoteForSelection(html_, selected);
}

void HtmlView::exportToPdf(pdf::PdfDocument& pdf, const richtext::PageOptions& options) {
    auto ctx = contextPtr();
    if (!ctx) throw std::logic_error("HtmlView needs a UI context to paginate");
    auto width = std::max(1.f, options.width - options.margins.left - options.margins.right);
    auto print = renderDocument(width, {themeTokens(Theme::Daylight), false});
    auto layout = richtext::RichLayoutEngine::layout(print, ctx->glyphs.fonts, width, 14, 1,
                                                     &images_, ctx->glyphs.monospaceFonts());
    richtext::DocumentPaginator::exportToPdf(pdf, layout, options, &images_);
}
} // namespace nuski::html
