// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/richtext/document_view.h>
#include <nuski/core/unicode_norm.h>
#include <nuski/ui/ui_context.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace nuski::richtext {
namespace {
using namespace gfx;

bool isWord(std::string_view str, std::size_t at) {
    auto cp = decodeUtf8(str, at).codepoint;
    return cp == U'_' || core::isLetterOrNumber(cp);
}

float clamped(float n, float maximum) {
    return std::isfinite(n) ? std::clamp(n, 0.f, std::max(0.f, maximum)) : 0;
}

DocPos clampPosition(const RichLayout& layout, DocPos pos) {
    pos = std::min(pos, layout.end());
    auto text = layout.text(pos.blockIndex);
    auto& offset = pos.utf8Offset;
    offset = std::min(offset, text.size());
    while (offset && offset < text.size() && (text[offset] & 0xc0) == 0x80) --offset;
    return pos;
}

void repaint(ui::UiContext* ctx) {
    if (ctx && ctx->window) ctx->window->requestFrame();
}

// Snap shared source boundaries once in physical pixels. Independent
// rounding of tile widths leaves gaps at fractional zoom.
RectF snappedTile(RectF box, const DocumentImageCache::Entry& entry, const DocumentImageCache::Tile& tile) {
    auto x = [&](unsigned u) { return std::round(box.x + box.width * (float(u) / entry.width)); };
    auto y = [&](unsigned v) { return std::round(box.y + box.height * (float(v) / entry.height)); };
    return {x(tile.x), y(tile.y), x(tile.x + tile.image.width) - x(tile.x),
            y(tile.y + tile.image.height) - y(tile.y)};
}

Image reduced(const Image& image, unsigned width, unsigned height) {
    Image result{width, height, std::vector<std::uint8_t>(width * height * 4)};
    for (unsigned y = 0; y < height; ++y) {
        unsigned v = (2 * y + 1) * image.height / (2 * height);
        for (unsigned x = 0; x < width; ++x) {
            unsigned u = (2 * x + 1) * image.width / (2 * width);
            std::copy_n(image.pixels.data() + (v * image.width + u) * 4, 4,
                        result.pixels.data() + (y * width + x) * 4);
        }
    }
    return result;
}

// Mirror SkylineAtlas::Page::place. A partial shelf only accepts its own
// height bucket, and spare height cannot be pooled across pinned pages.
struct ShelfPage {
    struct Shelf { unsigned height, used; };
    std::vector<Shelf> shelves;
    unsigned nextY{};

    bool place(const Image& image, unsigned limit) {
        constexpr auto side = SkylineAtlas::initialSize;
        unsigned width = std::min(image.width, limit) + 2u;
        unsigned height = (std::min(image.height, limit) + 5u) & ~3u;
        for (auto& shelf : shelves) {
            if (shelf.height != height || shelf.used + width > side) continue;
            shelf.used += width;
            return true;
        }
        if (width > side || nextY + height > side) return false;
        shelves.push_back({height, width});
        nextY += height;
        return true;
    }
};

struct TileSprite {
    const Image& image;
    std::string key;
    std::optional<AtlasRegion> region{};

    void upload(ui::SpriteAtlasCache& sprites, unsigned limit) {
        auto width = std::min(image.width, limit), height = std::min(image.height, limit);
        auto id = key + "/" + std::to_string(width) + "/" + std::to_string(height);
        region = sprites.find(id);
        if (region) return;
        if (width == image.width && height == image.height) region = sprites.get(std::move(id), image);
        else region = sprites.get(std::move(id), reduced(image, width, height));
    }

    void draw(Painter& painter, RectF bounds) const {
        if (region) return painter.drawSprite(bounds, *region);
        // Even a 1x1 upload is impossible if other frames lock every page.
        auto p = image.pixels.data() + (image.height / 2 * image.width + image.width / 2) * 4;
        painter.fillRoundedRect(bounds, {}, {p[0], p[1], p[2], p[3]});
    }
};

struct TileSprites {
    ui::SpriteAtlasCache& sprites;
    // Scope borrowed tiles and their content keys to this paint. Repeated
    // runs and upload retries share the same revision key.
    using Id = std::pair<std::string_view, std::size_t>;
    std::map<Id, TileSprite> tiles{};
    std::uint64_t token{reinterpret_cast<std::uintptr_t>(this)};
    ~TileSprites() { sprites.atlas.releaseFrameFence(token); }

    void add(const DocumentImageCache& cache, std::uint64_t generation, Id id, const Image& image) {
        if (tiles.contains(id)) return;
        auto key = "richtext/" + std::to_string(reinterpret_cast<std::uintptr_t>(&cache)) + "/" +
                   std::to_string(generation) + "/" + std::to_string(cache.entryRevision(generation, id.first)) +
                   "/" + std::to_string(id.second);
        tiles.emplace(id, TileSprite{image, std::move(key)});
    }

    bool fits(unsigned limit) const {
        ShelfPage pages[3];
        for (const auto& item : tiles) {
            const auto& image = item.second.image;
            if (!pages[0].place(image, limit) && !pages[1].place(image, limit) &&
                !pages[2].place(image, limit)) return false;
        }
        return true;
    }

    unsigned tileLimit() const {
        unsigned high = DocumentImageCache::maxTileSide;
        if (tiles.size() > 3) {
            auto across = static_cast<unsigned>(std::ceil(std::sqrt(double(tiles.size()) / 3)));
            unsigned bucket = (SkylineAtlas::initialSize / across) & ~3u;
            high = bucket > 5 ? bucket - 5 : 1;
        }
        if (fits(high)) return high;
        unsigned low = 1;
        while (high - low > 1) {
            auto mid = low + (high - low) / 2;
            if (fits(mid)) low = mid;
            else high = mid;
        }
        return low;
    }

    void prepare() {
        if (tiles.empty()) return;
        // Existing UI sprites may fragment the atlas. Retry before emitting
        // any draw commands so a retry can safely reclaim our earlier pages.
        for (unsigned limit = tileLimit(); ; limit = std::max(1u, limit / 2)) {
            bool complete = true;
            for (auto& item : tiles) {
                auto& tile = item.second;
                tile.upload(sprites, limit);
                if (tile.region) sprites.atlas.pinPageForRead(tile.region->page, token);
                else complete = false;
                if (!complete && limit > 1) break;
            }
            if (complete || limit == 1) return;
            sprites.atlas.releaseFrameFence(token);
        }
    }
};

struct Canvas {
    Painter& painter;
    ui::UiContext& ctx;
    const RichLayout& layout;
    DocumentImageCache* cache;
    PointF origin;
    RectF clip;
    float factor;

    RectF map(RectF r) const {
        return {origin.x + r.x * factor, origin.y + r.y * factor, r.width * factor, r.height * factor};
    }

    void fill(RectF r, Color color) const {
        auto box = map(r).intersected(clip);
        if (!box.empty() && color.a) painter.fillRoundedRect(box, {}, ui::UiContext::rgba(color));
    }

    void border(const BorderLine& line) const {
        bool vertical = line.from.x == line.to.x;
        auto a = origin + line.from * factor;
        auto b = origin + line.to * factor;
        float w = line.edge.width * factor;
        RectF box = vertical ? RectF{a.x - w / 2, a.y, w, b.y - a.y}
                             : RectF{a.x, a.y - w / 2, b.x - a.x, w};
        auto visible = box.intersected(clip);
        if (visible.empty()) return;
        if (line.edge.style == BorderStyle::Solid) {
            painter.fillRoundedRect(visible, {}, ui::UiContext::rgba(line.edge.color));
            return;
        }
        // Clip the other three sides, preserving the phase along this edge.
        painter.pushClip(visible);
        if (vertical) box.width = 3 * w;
        else box.height = 3 * w;
        bool dotted = line.edge.style == BorderStyle::Dotted;
        painter.strokeDashedRect(box, line.edge.color, w, dotted ? w : 3 * w, dotted ? w : 2 * w);
        painter.popClip();
    }

    void collectTiles(TileSprites& sprites, std::span<const InlineRun> runs) const {
        if (!cache) return;
        for (const auto& r : runs) {
            if (!r.image || map(r.rect).intersected(clip).empty()) continue;
            auto entry = cache->find(layout.generation(), r.imageKey);
            if (!entry) continue;
            for (std::size_t i = 0; i < entry->tiles.size(); ++i) {
                const auto& tile = entry->tiles[i];
                if (!snappedTile(map(r.rect), *entry, tile).intersected(clip).empty())
                    sprites.add(*cache, layout.generation(), {r.imageKey, i}, tile.image);
            }
        }
    }

    void image(const InlineRun& r, RectF box, const TileSprites& sprites) const {
        auto entry = cache ? cache->find(layout.generation(), r.imageKey) : nullptr;
        if (!entry) {
            if (r.altText.empty()) return;
            float s = ctx.scale;
            RectF logical{box.x / s, box.y / s, box.width / s, box.height / s};
            ctx.text(painter, logical, r.altText, ctx.theme.text, r.fontSize * factor / s);
            return;
        }
        for (std::size_t i = 0; i < entry->tiles.size(); ++i) {
            const auto& tile = entry->tiles[i];
            auto bounds = snappedTile(box, *entry, tile);
            if (bounds.intersected(clip).empty()) continue;
            sprites.tiles.at({r.imageKey, i}).draw(painter, bounds);
        }
    }

    void run(const InlineRun& r, const TileSprites& sprites) const {
        auto box = map(r.rect);
        if (box.intersected(clip).empty()) return;
        if (r.image) return image(r, box, sprites);
        auto color = r.style.foreground.value_or(r.style.href.empty() ? ctx.theme.text : ctx.theme.link);
        ctx.glyphs.draw(painter, r.shaped, box.x, origin.y + factor * r.baseline,
                        factor * r.fontSize, color, r.usesMonospaceFont);
        if (r.style.underline || !r.style.href.empty()) fill({r.rect.x, r.baseline + 1, r.rect.width, 1}, color);
        if (r.style.strike) fill({r.rect.x, r.baseline - .3f * r.fontSize, r.rect.width, 1}, color);
    }
};
} // namespace

DocumentView::DocumentView(RichDocument doc, DocumentImageCache* images)
    : Widget(ui::SemanticRole::RichText), layoutCache_(detail::createRichLayoutCache()), images_(images) {
    states.focusable = true;
    preferred = {480, 320};
    setDocument(std::move(doc));
}

void DocumentView::setDocument(RichDocument doc) {
    auto plain = doc.plainText();
    onCancel();
    detail::clearRichLayoutCache(*layoutCache_, true);
    document_ = std::move(doc);
    value = std::move(plain);
    layout_ = {};
    matchIndex_ = {};
    dirtyBlock_.reset();
    width_ = 0;
    anchor_ = caret_ = {};
    pendingSelectAll_ = false;
    offset_ = {};
    targetBlock_.reset();
    pendingOffset_.reset();
    matches_.clear();
    current_ = 0;
    reveal_ = !query_.empty();
    repaint(contextPtr());
    hover({});
}

void DocumentView::updateDocumentWithoutRepaint(RichDocument doc) {
    auto plain = doc.plainText();
    detail::clearRichLayoutCache(*layoutCache_, false);
    document_ = std::move(doc);
    value = std::move(plain);
    dirtyBlock_.reset();
    width_ = 0;
}

void DocumentView::updateDocument(RichDocument doc) {
    updateDocumentWithoutRepaint(std::move(doc));
    if (auto ctx = contextPtr()) {
        ensureLayout(*ctx);
        repaint(ctx);
    }
}

void DocumentView::setImageCache(DocumentImageCache* images) {
    detail::clearRichLayoutCache(*layoutCache_, false);
    images_ = images;
    width_ = 0;
    repaint(contextPtr());
}

void DocumentView::setZoom(float zoom) {
    if (!std::isfinite(zoom)) return;
    zoom_ = std::clamp(zoom, .5f, 3.f);
    repaint(contextPtr());
    hover({});
}

void DocumentView::invalidateEdit(std::optional<std::size_t> block) {
    if (block && width_ && (!dirtyBlock_ || dirtyBlock_ == block)) {
        dirtyBlock_ = block;
        return;
    }
    dirtyBlock_.reset();
    width_ = 0;
    detail::clearRichLayoutCache(*layoutCache_, false);
}

namespace {
const LineBox* bestAnchorLine(const std::vector<LineBox>& lines, const std::vector<float>& maxBottom,
                              const std::vector<float>& minTop, float y) {
    auto it = std::upper_bound(maxBottom.begin(), maxBottom.end(), y);
    const LineBox* best = nullptr;
    for (auto i = std::size_t(it - maxBottom.begin()); i < lines.size(); ++i) {
        if (minTop[i] > y && best) break;
        if (lines[i].rect.bottom() <= y) continue;
        if (!best || std::abs(lines[i].rect.y - y) < std::abs(best->rect.y - y)) best = &lines[i];
    }
    return best;
}
} // namespace

std::optional<DocumentView::ScrollAnchor> DocumentView::captureAnchor() const {
    if (pendingOffset_ || targetBlock_ || layout_.lines().empty()) return {};
    const auto* line = bestAnchorLine(layout_.lines(), layout_.lineMaxBottom_.maxBottom,
                                      layout_.lineMaxBottom_.minTop, offset_.y);
    if (!line) return {};
    DocPos pos = layout_.end();
    for (const auto& run : std::span(layout_.runs()).subspan(line->firstRun, line->runCount))
        if (!run.marker) pos = std::min(pos, run.start);
    return ScrollAnchor{pos, double(offset_.y) - line->rect.y};
}

void DocumentView::restoreAnchor(const std::optional<ScrollAnchor>& anchor) {
    if (!anchor) return;
    const LineBox* line = nullptr;
    layout_.caretRun(clampPosition(layout_, anchor->position), &line);
    if (line) offset_.y = float(line->rect.y + anchor->dy);
}

bool DocumentView::layoutCurrent(ui::UiContext& ctx, float width, float scale) const {
    const auto& fonts = ctx.glyphs.fonts;
    auto mono = ctx.glyphs.monospaceFonts();
    auto revision = mono ? mono->revision() : 0;
    auto imageRevision = images_ ? images_->revision() : 0;
    return fonts_ == &fonts && mono_ == mono && fonts.revision() == fontRevision_ &&
           monoRevision_ == revision && width == width_ && scale == scale_ && imageRevision == imageRevision_;
}

void DocumentView::ensureLayout(ui::UiContext& ctx) {
    const float width = std::max(1.f, bounds.width / zoom_);
    const float scale = zoom_ * ctx.scale;
    auto& fonts = ctx.glyphs.fonts;
    auto mono = ctx.glyphs.monospaceFonts();
    const bool stable = layoutCurrent(ctx, width, scale);
    if (stable && !dirtyBlock_) return restorePosition();
    auto anchor = captureAnchor();
    if (stable)
        layout_ = detail::layoutCachedPatch(document_, fonts, width, 14, scale, images_, mono,
                                             *layoutCache_, std::move(layout_), *dirtyBlock_);
    else {
        if (dirtyBlock_) detail::clearRichLayoutCache(*layoutCache_, false);
        layout_ = detail::layoutCached(document_, fonts, width, 14, scale, images_, mono, *layoutCache_);
    }
    dirtyBlock_.reset();
    width_ = width;
    scale_ = scale;
    fonts_ = &fonts;
    mono_ = mono;
    fontRevision_ = fonts.revision();
    monoRevision_ = mono ? mono->revision() : 0;
    imageRevision_ = images_ ? images_->revision() : 0;
    anchor_ = clampPosition(layout_, anchor_);
    caret_ = pendingSelectAll_ ? layout_.end() : clampPosition(layout_, caret_);
    pendingSelectAll_ = false;
    refreshMatches();
    restoreAnchor(anchor);
    restorePosition();
    if (reveal_) revealMatch();
}

void DocumentView::paint(Painter& painter, ui::UiContext& ctx) {
    ensureLayout(ctx);
    float factor = zoom_ * ctx.scale;
    auto box = ctx.physical(bounds);
    auto clip = ctx.physical(clippedBounds);
    Canvas canvas{painter, ctx, layout_, images_, {box.x - factor * offset_.x, box.y - factor * offset_.y},
                  clip, factor};
    painter.pushClip(clip);
    const float top = offset_.y + (clippedBounds.y - bounds.y) / zoom_;
    const float bottom = top + clippedBounds.height / zoom_;
    auto visible = [=](const auto& items, const detail::VerticalIndex& index) {
        auto [first, count] = index.range(top, bottom);
        return std::span(items).subspan(first, count);
    };
    for (const auto& fill : visible(layout_.fills(), layout_.fillIndex_)) canvas.fill(fill.rect, fill.color);
    for (const auto& edge : visible(layout_.borders(), layout_.borderIndex_)) canvas.border(edge);
    auto [first, count] = matchIndex_.range(top, bottom);
    for (auto i = first; i < first + count; ++i) {
        Color ink = i == current_ ? Color{255, 154, 0, 180} : Color{255, 224, 60, 130};
        for (auto rect : matches_[i].rects) canvas.fill(rect, ink);
    }
    auto runs = layout_.visibleRuns(top, bottom);
    for (auto rect : layout_.visibleSelection(anchor_, caret_, runs)) canvas.fill(rect, ctx.theme.selection);
    TileSprites sprites{ctx.sprites};
    canvas.collectTiles(sprites, runs);
    sprites.prepare();
    for (const auto& run : runs) canvas.run(run, sprites);
    painter.popClip();
    // UiContext clears Widget::hovered on leave without dispatching onMove.
    if (!hovered) hover({});
}

std::string DocumentView::selectedPlainText() const {
    return pendingSelectAll_ ? document_.plainText() : layout_.selectedPlainText(anchor_, caret_);
}

void DocumentView::selectAll() {
    anchor_ = {};
    pendingSelectAll_ = !width_;
    caret_ = layout_.end();
    repaint(contextPtr());
}

void DocumentView::selectWord(DocPos pos) {
    auto str = layout_.text(pos.blockIndex);
    if (str.empty()) return;
    auto stops = graphemeBreakOffsets(str);
    auto it = std::lower_bound(stops.begin(), stops.end(), pos.utf8Offset);
    auto first = std::min(std::size_t(it - stops.begin()), stops.size() - 2);
    if (first && !isWord(str, stops[first]) && isWord(str, stops[first - 1])) --first;
    auto last = first + 1;
    if (isWord(str, stops[first])) {
        while (first && isWord(str, stops[first - 1])) --first;
        while (stops[last] < str.size() && isWord(str, stops[last])) ++last;
    }
    anchor_ = {pos.blockIndex, stops[first]};
    caret_ = {pos.blockIndex, stops[last]};
}

void DocumentView::hover(std::string href) {
    if (hoverLink_ == href) return;
    hoverLink_ = std::move(href);
    linkHovered.emit(hoverLink_);
}

window::CursorShape DocumentView::cursorShape() const {
    return hoverLink_.empty() ? window::CursorShape::Text : window::CursorShape::Pointer;
}

PointF DocumentView::local(float x, float y) const {
    return offset_ + PointF{(x - bounds.x) / zoom_, (y - bounds.y) / zoom_};
}

bool DocumentView::onPointer(const window::PointerButtonEvent& e, ui::UiContext& ctx) {
    if (e.button != window::MouseButton::Left) return false;
    ensureLayout(ctx);
    auto point = local(e.x, e.y);
    auto link = ui::contains(clippedBounds, e.x, e.y) ? layout_.linkAt(point) : std::string{};
    if (e.pressed) {
        states.pressed = true;
        anchor_ = caret_ = layout_.hitTest(point);
        pressedLink_ = link;
        wordSelected_ = e.clickCount >= 2;
        if (wordSelected_) selectWord(caret_);
        return true;
    }
    if (!states.pressed) return false;
    if (!wordSelected_) caret_ = layout_.hitTest(point);
    bool activate = !link.empty() && link == pressedLink_ && anchor_ == caret_;
    onCancel();
    if (activate) linkActivated.emit(link);
    return true;
}

bool DocumentView::onMove(const window::PointerMoveEvent& e, ui::UiContext& ctx) {
    ensureLayout(ctx);
    auto point = local(e.x, e.y);
    if (states.pressed && !wordSelected_) {
        caret_ = layout_.hitTest(point);
        if (caret_ != anchor_) pressedLink_.clear();
    }
    hover(ui::contains(clippedBounds, e.x, e.y) ? layout_.linkAt(point) : std::string{});
    return true;
}

void DocumentView::onCancel() {
    Widget::onCancel();
    pressedLink_.clear();
    wordSelected_ = false;
}

void DocumentView::onFocus(bool focused) {
    if (focused) return;
    onCancel();
    hover({});
}

PointF DocumentView::boundedOffset(PointF point) const {
    return {clamped(point.x, layout_.width() - bounds.width / zoom_),
            clamped(point.y, layout_.height() - bounds.height / zoom_)};
}

void DocumentView::restorePosition() {
    if (dirtyBlock_ || width_ != std::max(1.f, bounds.width / zoom_)) return;
    auto point = pendingOffset_.value_or(offset_);
    pendingOffset_.reset();
    const auto& blocks = layout_.blockBounds();
    if (targetBlock_ && *targetBlock_ >= blocks.size()) targetBlock_.reset();
    if (targetBlock_) point = {0, blocks[*targetBlock_].y};
    offset_ = boundedOffset(point);
}

void DocumentView::setScrollOffset(PointF point) {
    targetBlock_.reset();
    reveal_ = false;
    pendingOffset_ = point;
    // Keep the request pending if the last layout predates an image or font
    // update. Otherwise the next reflow would anchor the old, clamped value.
    if (auto* ctx = contextPtr()) {
        if (layoutCurrent(*ctx, std::max(1.f, bounds.width / zoom_), zoom_ * ctx->scale))
            restorePosition();
    } else if (!images_ || images_->revision() == imageRevision_) {
        restorePosition();
    }
    repaint(contextPtr());
    hover({});
}

bool DocumentView::scrollToBlock(std::size_t index) {
    if (index >= document_.blocks.size()) return false;
    targetBlock_ = index;
    reveal_ = false;
    pendingOffset_.reset();
    restorePosition();
    repaint(contextPtr());
    hover({});
    return true;
}

bool DocumentView::canConsumeScroll(float dx, float dy) const {
    if (!std::isfinite(dx) || !std::isfinite(dy)) return false;
    auto point = boundedOffset(offset_ + PointF{dx / zoom_, dy / zoom_});
    return point.x != offset_.x || point.y != offset_.y;
}

bool DocumentView::onScroll(const window::ScrollEvent& e, ui::UiContext& ctx) {
    ensureLayout(ctx);
    float dx = e.deltaX, dy = e.deltaY;
    if (e.mods & window::ModCtrl) {
        setZoom(zoom_ - .001f * dy);
        return true;
    }
    if ((e.mods & window::ModShift) && !dx) std::swap(dx, dy);
    if (!canConsumeScroll(dx, dy)) return false;
    targetBlock_.reset();
    offset_ = boundedOffset(offset_ + PointF{dx / zoom_, dy / zoom_});
    hover(ui::contains(clippedBounds, e.x, e.y) ? layout_.linkAt(local(e.x, e.y)) : std::string{});
    return true;
}

namespace {
PointF keyOffset(window::Key key, PointF from, float page, float height) {
    using window::Key;
    constexpr float step = 24;
    switch (key) {
    case Key::Up: return {from.x, from.y - step};
    case Key::Down: return {from.x, from.y + step};
    case Key::Left: return {from.x - step, from.y};
    case Key::Right: return {from.x + step, from.y};
    case Key::PageUp: return {from.x, from.y - page};
    case Key::PageDown: return {from.x, from.y + page};
    case Key::Home: return {};
    case Key::End: return {0, height};
    default: return from;
    }
}
} // namespace

bool DocumentView::scrollKey(window::Key key) {
    auto page = .9f * bounds.height / zoom_;
    auto point = boundedOffset(keyOffset(key, offset_, page, layout_.height()));
    if (point.x == offset_.x && point.y == offset_.y) return false;
    setScrollOffset(point);
    return true;
}

bool DocumentView::onKey(const window::KeyEvent& e, ui::UiContext& ctx) {
    if (!e.pressed) return false;
    ensureLayout(ctx);
    if (!e.mods) return scrollKey(e.key);
    if (!(e.mods & (window::ModCtrl | window::ModSuper))) return false;
    if (e.key == window::Key::A) selectAll();
    else if (e.key == window::Key::C && anchor_ != caret_) ctx.copy(selectedPlainText());
    else return false;
    return true;
}

void DocumentView::refreshMatches() {
    const DocPos previous = current_ < matches_.size() ? matches_[current_].start : DocPos{};
    matches_ = layout_.findText(query_);
    matchIndex_ = {};
    current_ = 0;
    auto distance = [previous](DocPos p) {
        auto delta = [](auto a, auto b) { return std::max(a, b) - std::min(a, b); };
        return std::pair{delta(p.blockIndex, previous.blockIndex), delta(p.utf8Offset, previous.utf8Offset)};
    };
    for (std::size_t i = 0; i < matches_.size(); ++i) {
        if (distance(matches_[i].start) < distance(matches_[current_].start)) current_ = i;
        float top = std::numeric_limits<float>::infinity(), bottom = -top;
        for (auto rect : matches_[i].rects) {
            top = std::min(top, rect.y);
            bottom = std::max(bottom, rect.bottom());
        }
        matchIndex_.add(top, bottom);
    }
    matchIndex_.finish();
}

void DocumentView::setFindQuery(std::string query) {
    if (auto* ctx = contextPtr()) ensureLayout(*ctx);
    if (query != query_) matches_.clear();
    query_ = std::move(query);
    refreshMatches();
    reveal_ = !query_.empty();
    revealMatch();
    repaint(contextPtr());
}

void DocumentView::revealMatch() {
    if (matches_.empty() || matches_[current_].rects.empty()) return;
    reveal_ = false;
    targetBlock_.reset();
    pendingOffset_.reset();
    auto rect = matches_[current_].rects.front();
    offset_ = boundedOffset({rect.x - 8, rect.y - bounds.height / zoom_ * .25f});
}

bool DocumentView::nextFindMatch() {
    if (matches_.empty()) return false;
    current_ = (current_ + 1) % matches_.size();
    revealMatch();
    repaint(contextPtr());
    return true;
}

bool DocumentView::prevFindMatch() {
    if (matches_.empty()) return false;
    current_ = current_ ? current_ - 1 : matches_.size() - 1;
    revealMatch();
    repaint(contextPtr());
    return true;
}

} // namespace nuski::richtext
