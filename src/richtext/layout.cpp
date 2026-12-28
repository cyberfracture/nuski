// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/richtext/layout.h>
#include <nuski/core/unicode_norm.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <list>
#include <map>
#include <numeric>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace nuski::richtext {
namespace detail {
struct Piece {
    InlineRun run;
    float ascent{}, descent{}, shift{};
    std::uint8_t level{};
    bool breakAfter{}, newline{};
    bool endsWord() const { return breakAfter || newline; }
    bool needsSplit(float width) const { return !run.image && run.rect.width > width; }
};

struct Widths {
    float minimum{}, preferred{};
};

bool sameOptionalColor(const std::optional<Color>& a, const std::optional<Color>& b) noexcept {
    if (a.has_value() != b.has_value()) return false;
    return !a || (a->r == b->r && a->g == b->g && a->b == b->b && a->a == b->a);
}

bool sameInlineFlags(const InlineStyle& a, const InlineStyle& b) noexcept {
    return a.bold == b.bold && a.italic == b.italic && a.underline == b.underline &&
           a.strike == b.strike && a.monospace == b.monospace && a.verticalAlign == b.verticalAlign;
}

bool sameInlineStyle(const InlineStyle& a, const InlineStyle& b) noexcept {
    const bool sameSize = a.fontSizePx == b.fontSizePx ||
                          (std::isnan(a.fontSizePx) && std::isnan(b.fontSizePx));
    return sameInlineFlags(a, b) && sameSize && a.href == b.href &&
           a.fontFamily == b.fontFamily && sameOptionalColor(a.foreground, b.foreground) &&
           sameOptionalColor(a.background, b.background);
}

void mixHash(std::size_t& h, std::size_t v) noexcept {
    h ^= v + 0x9e3779b9u + (h << 6) + (h >> 2);
}

void hashOptColor(std::size_t& h, const std::optional<Color>& c) noexcept {
    mixHash(h, c ? std::size_t(c->rgba8()) + 1u : 0u);
}

void hashSpanKey(std::size_t& h, const InlineSpan& s) noexcept {
    mixHash(h, s.start);
    mixHash(h, s.length);
    const std::size_t bits = (s.style.bold ? 1u : 0u) | (s.style.italic ? 2u : 0u) |
                             (s.style.underline ? 4u : 0u) | (s.style.strike ? 8u : 0u) |
                             (s.style.monospace ? 16u : 0u) |
                             (static_cast<std::size_t>(s.style.verticalAlign) << 5);
    mixHash(h, bits);
    mixHash(h, std::isnan(s.style.fontSizePx) ? 0 : std::hash<float>{}(s.style.fontSizePx));
    mixHash(h, std::hash<std::string_view>{}(s.style.href));
    mixHash(h, std::hash<std::string_view>{}(s.style.fontFamily));
    hashOptColor(h, s.style.foreground);
    hashOptColor(h, s.style.background);
}

bool hasImageSpan(const Block& b) noexcept {
    for (const auto& s : b.spans)
        if (s.isImage) return true;
    return false;
}

struct TextShapeKeyView {
    BlockKind kind;
    int headingLevel;
    gfx::BidiDirection dir;
    std::string_view text;
    std::span<const InlineSpan> spans;
};

struct TextShapeKey {
    BlockKind kind;
    int headingLevel;
    gfx::BidiDirection dir;
    std::string text;
    std::vector<InlineSpan> spans;

    operator TextShapeKeyView() const noexcept { return {kind, headingLevel, dir, text, spans}; }
};

struct TextShapeKeyEqual {
    using is_transparent = void;
    bool operator()(TextShapeKeyView a, TextShapeKeyView b) const noexcept {
        auto equal = [](const InlineSpan& x, const InlineSpan& y) {
            return x.start == y.start && x.length == y.length && sameInlineStyle(x.style, y.style);
        };
        return a.kind == b.kind && a.headingLevel == b.headingLevel && a.dir == b.dir &&
               a.text == b.text && std::ranges::equal(a.spans, b.spans, equal);
    }
};

struct TextShapeKeyHash {
    using is_transparent = void;
    std::size_t operator()(TextShapeKeyView k) const noexcept {
        std::size_t h = std::hash<std::string_view>{}(k.text);
        mixHash(h, static_cast<std::size_t>(k.kind));
        mixHash(h, static_cast<std::size_t>(k.headingLevel));
        mixHash(h, static_cast<std::size_t>(k.dir));
        for (const auto& s : k.spans) hashSpanKey(h, s);
        return h;
    }
};

struct RichLayoutCache {
    static constexpr std::size_t kMaxShapedEntries = 4096;
    struct Key {
        const Block* block{};
        gfx::BidiDirection dir{gfx::BidiDirection::Auto};
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        std::size_t operator()(Key k) const noexcept {
            const auto h = std::hash<const void*>{}(k.block);
            return h ^ (static_cast<std::size_t>(k.dir) + 0x9e3779b9u + (h << 6) + (h >> 2));
        }
    };

    const RichDocument* document{};
    std::uint64_t generation{};
    const gfx::FontCollection* fonts{};
    std::uint64_t fontRevision{};
    const gfx::FontCollection* mono{};
    std::uint64_t monoRevision{};
    gfx::DocumentImageCache* images{};
    std::uint64_t imageRevision{};
    float base{};
    float scale{};
    std::unordered_map<Key, std::vector<Piece>, KeyHash> imagePieces;
    // Map nodes survive rehash. Only the list borrows their keys, and no
    // block-address cache holds pointers to evictable entries.
    using Recency = std::list<const TextShapeKey*>;
    struct Shaped {
        std::vector<Piece> pieces;
        Recency::iterator age;
    };
    Recency recent;
    std::unordered_map<TextShapeKey, Shaped, TextShapeKeyHash, TextShapeKeyEqual> shapedText;

    template<class Shape>
    const std::vector<Piece>& lookup(const Block& b, gfx::BidiDirection dir, Shape shape) {
        TextShapeKeyView view{b.kind, b.kind == BlockKind::Heading ? b.style.headingLevel : 0,
                              dir, b.text, b.spans};
        auto it = shapedText.find(view);
        if (it != shapedText.end()) {
            recent.splice(recent.begin(), recent, it->second.age);
            return it->second.pieces;
        }
        if (recent.size() >= kMaxShapedEntries) {
            auto old = shapedText.find(*recent.back());
            recent.pop_back();
            shapedText.erase(old);
        }
        TextShapeKey key{view.kind, view.headingLevel, dir, b.text, b.spans};
        it = shapedText.emplace(std::move(key), Shaped{shape(), {}}).first;
        try {
            it->second.age = recent.insert(recent.begin(), &it->first);
        } catch (...) {
            shapedText.erase(it);
            throw;
        }
        return it->second.pieces;
    }

    std::unordered_map<Key, Widths, KeyHash> intrinsics;

    void clear(bool clearShaped) noexcept {
        imagePieces.clear();
        intrinsics.clear();
        if (clearShaped) {
            recent.clear();
            shapedText.clear();
        }
        document = nullptr;
    }

    bool matchesFonts(const gfx::FontCollection& f, const gfx::FontCollection* m, float b, float s) const noexcept {
        const auto mRev = m ? m->revision() : 0;
        return fonts == &f && fontRevision == f.revision() && mono == m && monoRevision == mRev &&
               base == b && scale == s;
    }

    bool matchesDoc(const RichDocument& doc, gfx::DocumentImageCache* img) const noexcept {
        const auto revision = img ? img->revision() : 0;
        return document == &doc && generation == doc.generation && images == img && imageRevision == revision;
    }

    void sync(const RichDocument& doc, const gfx::FontCollection& f, const gfx::FontCollection* m,
              gfx::DocumentImageCache* img, float b, float s) {
        const bool sameFonts = matchesFonts(f, m, b, s);
        if (!sameFonts) clear(true);
        if (sameFonts && matchesDoc(doc, img)) return;
        imagePieces.clear();
        intrinsics.clear();
        document = &doc;
        generation = doc.generation;
        fonts = &f;
        fontRevision = f.revision();
        mono = m;
        monoRevision = m ? m->revision() : 0;
        images = img;
        imageRevision = img ? img->revision() : 0;
        base = b;
        scale = s;
    }
};

std::shared_ptr<RichLayoutCache> createRichLayoutCache() {
    return std::make_shared<RichLayoutCache>();
}

void clearRichLayoutCache(RichLayoutCache& cache, bool clearShapedText) noexcept {
    cache.clear(clearShapedText);
}
} // namespace detail

namespace {
using namespace gfx;
using detail::Piece;
using detail::RichLayoutCache;
using detail::Widths;

float dimension(float n) {
    return std::isfinite(n) ? std::clamp(n, 0.f, 1000000.f) : 0;
}

EdgeInsets margins(const BlockStyle& s) {
    auto safe = [](float n) { return std::isfinite(n) ? std::clamp(n, -1000000.f, 1000000.f) : 0.f; };
    const auto& m = s.margins;
    return {safe(m.left), safe(m.top), safe(m.right), safe(m.bottom)};
}

float requested(const BlockStyle& s, float available) {
    if (s.widthPx > 0) return dimension(s.widthPx);
    return available * std::min(100.f, dimension(s.widthPercent)) / 100;
}

float constrained(const BlockStyle& s, float width) {
    if (s.maxWidth > 0) width = std::min(width, s.maxWidth);
    return std::max({1.f, dimension(s.minWidth), width});
}

EdgeInsets insets(const BlockStyle& s, float fraction = 1) {
    const auto& b = s.borders;
    return {dimension(s.padding.left) + fraction * b.left.thickness(),
            dimension(s.padding.top) + fraction * b.top.thickness(),
            dimension(s.padding.right) + fraction * b.right.thickness(),
            dimension(s.padding.bottom) + fraction * b.bottom.thickness()};
}

float collapse(float a, float b) {
    return std::max({a, b, 0.f}) + std::min({a, b, 0.f});
}

struct Shelf {
    RectF box;
    FloatMode side;
};

struct Lane {
    float x, width;
};

struct Flow {
    Lane area;
    std::vector<Shelf> shelves{};

    float clear(float y, ClearMode mode) const {
        for (const auto& shelf : shelves) {
            bool left = shelf.side == FloatMode::Left;
            if (mode == ClearMode::Both || (left && mode == ClearMode::Left) ||
                (!left && mode == ClearMode::Right)) y = std::max(y, shelf.box.bottom());
        }
        return y;
    }

    Lane space(float& y, float needed, float height) const {
        for (;;) {
            float left = area.x, right = left + area.width;
            float next = std::numeric_limits<float>::infinity();
            for (const auto& shelf : shelves) {
                if (shelf.box.bottom() <= y || shelf.box.y >= y + height) continue;
                if (shelf.side == FloatMode::Left) left = std::max(left, shelf.box.right());
                else right = std::min(right, shelf.box.x);
                next = std::min(next, shelf.box.bottom());
            }
            if (right - left >= needed || !std::isfinite(next))
                return {left, std::max(1.f, right - left)};
            y = next;
        }
    }
};

struct Shaper {
    const FontCollection& fonts;
    const FontCollection* mono;
    DocumentImageCache* cache;
    std::uint64_t generation;
    float base, scale;
    RichLayoutCache* layoutCache{};
    BidiDirection inherited{BidiDirection::Auto};

    ShapedRun shapeText(std::string_view text, const InlineRun& r, const FontCollection& collection,
                        const TextShapeParams& params) const {
        const auto& s = r.style;
        if (!s.fontFamily.empty() && s.fontFamily != "monospace") {
            for (std::uint32_t i = 0; i < collection.faceCount(); ++i) {
                const auto& face = collection.face(i);
                if (face.names().family == s.fontFamily)
                    return TextLayout::shape(text, face, r.fontSize, params, scale, i);
            }
        }
        return TextLayout::shape(text, collection, r.fontSize, params, scale, s.bold ? 700 : 400, s.italic);
    }

    void image(Piece& p, const InlineSpan& span) const {
        auto& r = p.run;
        r.image = true;
        r.imageKey = span.imageKey;
        r.altText = span.altText;
        auto entry = cache ? cache->find(generation, r.imageKey) : nullptr;
        float w = entry ? float(entry->width) : base;
        float h = entry ? float(entry->height) : base;
        r.rect.width = dimension(span.imgWidth);
        r.rect.height = dimension(span.imgHeight);
        if (!r.rect.width) r.rect.width = r.rect.height ? r.rect.height * w / h : w;
        if (!r.rect.height) r.rect.height = r.rect.width * h / w;
        p.ascent = r.rect.height = dimension(r.rect.height);
        r.rect.width = dimension(r.rect.width);
    }

    void shape(Piece& p, std::string_view str) const {
        auto& r = p.run;
        r.usesMonospaceFont = r.style.monospace && mono;
        const auto& collection = r.usesMonospaceFont ? *mono : fonts;
        TextShapeParams params;
        params.direction = p.level % 2 ? BidiDirection::Rtl : BidiDirection::Ltr;
        r.shaped = shapeText(str, r, collection, params);
        r.rect.width = float(r.shaped.width()) / scale;
        auto metrics = [&](const FontFace& f) {
            auto m = f.metrics();
            float factor = r.fontSize / std::max(1, int(m.units_per_em));
            p.ascent = std::max(p.ascent, m.ascent * factor);
            p.descent = std::max(p.descent, (std::max(0, int(m.line_gap)) - m.descent) * factor);
        };
        metrics(collection.primary());
        for (const auto& g : r.shaped.glyphs)
            if (g.face_id) metrics(collection.face(g.face_id));
        r.rect.height = p.ascent + p.descent;
    }

    void style(Piece& p, const Block& b, const InlineSpan* span) const {
        auto& r = p.run;
        if (span) r.style = span->style;
        float size = base;
        if (b.kind == BlockKind::Heading) {
            size *= 2.2f - std::clamp(b.style.headingLevel, 1, 6) * .2f;
            r.style.bold = true;
        }
        if (b.kind == BlockKind::Pre || r.style.fontFamily == "monospace") r.style.monospace = true;
        if (r.style.verticalAlign != VerticalAlign::Normal) {
            p.shift = size * (r.style.verticalAlign == VerticalAlign::Sub ? .2f : -.35f);
            size *= .75f;
        }
        if (r.style.fontSizePx > 0) size = r.style.fontSizePx;
        r.fontSize = std::clamp(size, 1.f, 512.f);
    }

    Piece piece(const Block& b, std::size_t index, std::size_t pos, std::size_t end,
                const InlineSpan* span, std::uint8_t level) const {
        Piece p{};
        p.run.start = {index, pos};
        p.run.end = {index, end};
        p.level = level;
        style(p, b, span);
        if (span && span->isImage) image(p, *span);
        else shape(p, std::string_view(b.text).substr(pos, end - pos));
        return p;
    }

    // Split at style and embedding boundaries while retaining paragraph levels.
    // Legal line breaks are independent of the boundaries between spans.
    std::vector<Piece> pieces(const Block& b, std::size_t index) const;
    const std::vector<Piece>& cachedPieces(const Block& b) const {
        const RichLayoutCache::Key key{&b, inherited};
        if (!detail::hasImageSpan(b))
            return layoutCache->lookup(b, inherited, [&] { return pieces(b, 0); });
        auto& images = layoutCache->imagePieces;
        if (auto it = images.find(key); it != images.end()) return it->second;
        return images.emplace(key, pieces(b, 0)).first->second;
    }
};

struct Breaks {
    std::vector<LineBreakPoint> points;
    std::size_t i{};
    std::size_t next(std::size_t pos, std::size_t end) {
        while (i < points.size() && points[i].byte_offset <= pos) ++i;
        return i < points.size() ? std::min(end, points[i].byte_offset) : end;
    }
};

const InlineSpan* spanAt(const Block& b, std::size_t pos, std::size_t& end) {
    auto it = std::lower_bound(b.spans.begin(), b.spans.end(), pos,
        [](const auto& span, auto offset) { return span.start + span.length <= offset; });
    if (it == b.spans.end()) return nullptr;
    if (it->start > pos) {
        end = std::min(end, it->start);
        return nullptr;
    }
    auto limit = it->start + it->length;
    end = it->isImage ? limit : std::min(end, limit);
    return &*it;
}

std::vector<Piece> Shaper::pieces(const Block& b, std::size_t index) const {
    std::vector<Piece> out;
    std::string_view text = b.text;
    Breaks breaks{findLineBreakPoints(text)};
    std::size_t pos = 0;
    for (;;) {
        auto stop = std::min(text.size(), text.find_first_of("\r\n", pos));
        auto bidi = resolveBidiParagraph(text.substr(pos, stop - pos), inherited);
        auto origin = pos;
        for (const auto& run : bidi.logical_runs) {
            while (pos < origin + run.end_byte) {
                auto br = breaks.next(pos, stop);
                auto end = std::min(br, origin + run.end_byte);
                auto span = spanAt(b, pos, end);
                out.push_back(piece(b, index, pos, end, span, run.level));
                out.back().breakAfter = end == br || out.back().run.image;
                pos = end;
            }
        }
        if (origin == stop) out.push_back(piece(b, index, origin, origin, nullptr, bidi.base_level));
        out.back().newline = true;
        if (stop == text.size()) break;
        pos = stop + 1;
        if (text[stop] == '\r' && pos < text.size() && text[pos] == '\n') ++pos;
    }
    return out;
}

Widths textWidths(const Shaper& shaper, const Block& b) {
    Widths w;
    float word = 0, line = 0;
    for (const auto& p : shaper.cachedPieces(b)) {
        line += p.run.rect.width;
        word += p.run.rect.width;
        w.preferred = std::max(w.preferred, line);
        w.minimum = std::max(w.minimum, word);
        if (p.breakAfter) word = 0;
        if (p.newline) line = word = 0;
    }
    if (b.kind == BlockKind::Pre) w.minimum = w.preferred;
    return w;
}

Widths intrinsic(const Shaper&, const Block&);

std::string marker(const BlockStyle& style) {
    switch (style.listMarker) {
    case ListMarker::Decimal: return std::to_string(style.listIndex) + ".";
    case ListMarker::Disc: return "•";
    case ListMarker::Circle: return "○";
    case ListMarker::Square: return "▪";
    default: return {};
    }
}

struct Row {
    float width{}, ascent{}, descent{};
    std::vector<Piece> pieces;

    void add(Piece p) {
        width += p.run.rect.width;
        ascent = std::max(ascent, p.ascent - p.shift);
        descent = std::max(descent, p.descent + p.shift);
        pieces.push_back(std::move(p));
    }

    std::vector<std::size_t> visual() const {
        std::vector<std::uint8_t> levels;
        for (const auto& p : pieces) levels.push_back(p.level);
        std::vector<std::size_t> order;
        reorderVisualLevels(levels, order);
        return order;
    }
};

float aligned(TextAlign align, float extra) {
    if (align == TextAlign::Right) return extra;
    return align == TextAlign::Center ? extra / 2 : 0;
}

struct Cell {
    const TableCell* source;
    std::size_t row, bottom, left, right;
    RectF rect{};
    std::size_t fill{};
};

// One expiry per column avoids allocating a rows x columns occupancy grid.
struct Grid {
    std::vector<Cell> cells;
    std::vector<float> columns;
    float spacing;

    explicit Grid(const TableData& table) : spacing(table.borderCollapse ? 0 : dimension(table.cellSpacing)) {
        auto starts = table.cellColumns();
        for (std::size_t row = 0; row < table.rows.size(); ++row) {
            for (const auto& c : table.rows[row].cells) {
                auto col = starts[cells.size()];
                auto bottom = row + std::min(c.rowSpan, table.rows.size() - row);
                cells.push_back({&c, row, bottom, col, col + c.colSpan});
                columns.resize(std::max(columns.size(), col + c.colSpan));
            }
        }
    }

    void require(std::vector<float>& widths, const Cell& c, float need) const {
        float total = spacing * float(c.right - c.left - 1);
        for (auto i = c.left; i < c.right; ++i) total += widths[i];
        float extra = std::max(0.f, need - total) / float(c.right - c.left);
        for (auto i = c.left; i < c.right; ++i) widths[i] += extra;
    }

    void fixed(float width) {
        for (const auto& c : cells) {
            if (c.row) break;
            require(columns, c, requested(c.source->style, width));
        }
        auto unset = std::count(columns.begin(), columns.end(), 0.f);
        float remaining = width - std::accumulate(columns.begin(), columns.end(), 0.f);
        for (auto& w : columns) {
            if (!unset) w += std::max(0.f, remaining) / float(columns.size());
            else if (!w) w = std::max(1.f, remaining / float(unset));
        }
    }

    Widths measure(const Cell& c, const Shaper& shaper, float width, bool collapsed) const {
        Widths w;
        for (const auto& block : c.source->content()) {
            auto inner = intrinsic(shaper, block);
            w.minimum = std::max(w.minimum, inner.minimum);
            w.preferred = std::max(w.preferred, inner.preferred);
        }
        const auto& s = c.source->style;
        auto pad = insets(s, collapsed ? .5f : 1.f);
        w.minimum = std::max({w.minimum + pad.left + pad.right, s.minWidth, s.widthPx, 1.f});
        w.preferred = std::max({w.preferred + pad.left + pad.right, w.minimum, requested(s, width)});
        return w;
    }

    std::vector<float> limits(const Shaper& shaper, float available, bool collapsed) {
        auto preferred = columns;
        for (bool spanning : {false, true}) {
            for (const auto& c : cells) {
                if ((c.right - c.left > 1) != spanning) continue;
                auto w = measure(c, shaper, available, collapsed);
                require(columns, c, w.minimum);
                require(preferred, c, w.preferred);
            }
        }
        for (std::size_t i = 0; i < columns.size(); ++i)
            preferred[i] = std::max(preferred[i], columns[i]);
        return preferred;
    }

    void automatic(const Shaper& shaper, float available, bool collapsed, bool stretch) {
        auto preferred = limits(shaper, available, collapsed);
        float lo = std::accumulate(columns.begin(), columns.end(), 0.f);
        float hi = std::accumulate(preferred.begin(), preferred.end(), 0.f);
        float fraction = hi > lo ? std::clamp((available - lo) / (hi - lo), 0.f, 1.f) : 0;
        float surplus = stretch ? std::max(0.f, available - hi) : 0;
        for (std::size_t i = 0; i < columns.size(); ++i)
            columns[i] += (preferred[i] - columns[i]) * fraction + surplus / float(columns.size());
    }
};

// Resolve shared edges by width, then solid > dashed > dotted. Splitting
// at endpoints handles a spanning cell opposite several shorter edges.
struct Edges {
    struct Event {
        std::size_t at, id;
        bool start;
    };
    struct Candidate {
        Border edge;
        bool bottomEdge;
    };
    std::vector<Candidate> borders;
    std::map<std::pair<bool, std::size_t>, std::vector<Event>> groups;

    void add(bool vertical, std::size_t axis, std::size_t from, std::size_t to, Border border,
             bool bottomEdge = false) {
        border.width = border.thickness();
        if (!border.width || from == to) return;
        auto& events = groups[{vertical, axis}];
        events.push_back({from, borders.size(), true});
        events.push_back({to, borders.size(), false});
        borders.push_back({border, bottomEdge});
    }

    void box(std::size_t left, std::size_t top, std::size_t right, std::size_t bottom, Borders b) {
        add(false, top, left, right, b.top);
        add(true, left, top, bottom, b.left);
        add(true, right, top, bottom, b.right);
        add(false, bottom, left, right, b.bottom, true);
    }

    void resolve(std::vector<BorderLine>& out, const std::vector<float>& x, const TableBox& table) {
        auto y = [&](std::size_t r) { return r ? table.rowBottoms[r - 1] : table.rect.y; };
        for (auto& [axis, events] : groups) {
            auto point = [&](std::size_t t) {
                return axis.first ? PointF{x[axis.second], y(t)} : PointF{x[t], y(axis.second)};
            };
            std::sort(events.begin(), events.end(), [](auto a, auto b) { return a.at < b.at; });
            std::map<std::tuple<float, BorderStyle, std::size_t>, Candidate> active;
            auto prev = events.front().at;
            for (auto e : events) {
                if (prev < e.at && !active.empty()) {
                    const auto& winner = active.begin()->second;
                    out.push_back({point(prev), point(e.at), winner.edge, winner.bottomEdge});
                }
                auto b = borders[e.id];
                auto key = std::tuple{-b.edge.width, b.edge.style, e.id};
                if (e.start) active.emplace(key, b);
                else active.erase(key);
                prev = e.at;
            }
        }
    }
};

float indent(const Block& b, float base) {
    int depth = std::clamp(b.style.quoteDepth, 0, 32);
    if (b.kind == BlockKind::Blockquote) depth = std::max(1, depth);
    if (b.kind == BlockKind::ListItem) depth += 1 + std::clamp(b.style.listDepth, 0, 32);
    return float(depth) * 1.5f * base;
}

Widths tableWidths(const Shaper& shaper, const TableData& data) {
    Grid grid(data);
    float spacing = grid.spacing * float(grid.columns.size() + 1);
    auto preferred = grid.limits(shaper, 0, data.borderCollapse);
    return {std::accumulate(grid.columns.begin(), grid.columns.end(), spacing),
            std::accumulate(preferred.begin(), preferred.end(), spacing)};
}

Widths intrinsic(const Shaper& shaper, const Block& b) {
    const RichLayoutCache::Key key{&b, shaper.inherited};
    if (auto it = shaper.layoutCache->intrinsics.find(key); it != shaper.layoutCache->intrinsics.end())
        return it->second;
    bool table = b.kind == BlockKind::Table;
    auto w = table ? tableWidths(shaper, b.table) : textWidths(shaper, b);
    Widths children;
    for (const auto& child : b.children) {
        auto nested = intrinsic(shaper, child);
        auto m = margins(child.style);
        float gap = children.minimum ? dimension(b.style.flexGap) : 0;
        auto combine = [&](float current, float next) {
            next += m.left + m.right;
            return b.style.flexRow ? current + gap + next : std::max(current, next);
        };
        children.minimum = combine(children.minimum, nested.minimum);
        children.preferred = combine(children.preferred, nested.preferred);
    }
    auto pad = insets(b.style, table && b.table.borderCollapse ? .5f : 1.f);
    float extra = pad.left + pad.right + indent(b, shaper.base);
    w.minimum = std::max({std::max(w.minimum, children.minimum) + extra,
                          dimension(b.style.minWidth), dimension(b.style.widthPx)});
    w.preferred = std::max(std::max(w.preferred, children.preferred) + extra, w.minimum);
    shaper.layoutCache->intrinsics.emplace(key, w);
    return w;
}

bool wraps(const Block& b) {
    return b.kind != BlockKind::Pre && b.kind != BlockKind::Table && b.children.empty();
}

float wordWidth(const std::vector<Piece>& parts, std::size_t i) {
    float width = 0;
    for (; i < parts.size(); ++i) {
        width += parts[i].run.rect.width;
        if (parts[i].endsWord()) break;
    }
    return width;
}

} // namespace

class LayoutBuilder {
    RichLayout out;
    Shaper shaper;
    std::size_t index{};
    TextAlign alignment{TextAlign::Left};
    bool measuring{};

    struct Inherit {
        LayoutBuilder& owner;
        BidiDirection direction;
        TextAlign align;
        Inherit(LayoutBuilder& builder, const BlockStyle& s)
            : owner(builder), direction(builder.shaper.inherited), align(builder.alignment) {
            if (s.direction != BidiDirection::Auto) owner.shaper.inherited = s.direction;
            if (s.align != TextAlign::Left) owner.alignment = s.align;
        }
        ~Inherit() {
            owner.shaper.inherited = direction;
            owner.alignment = align;
        }
    };

    void border(RectF r, const BlockStyle& s) {
        auto add = [&](PointF from, PointF to, Border edge, bool bottomEdge = false) {
            edge.width = edge.thickness();
            if (edge.width) out.borders_.push_back({from, to, edge, bottomEdge});
        };
        add({r.x, r.y}, {r.right(), r.y}, s.borders.top);
        add({r.x, r.y}, {r.x, r.bottom()}, s.borders.left);
        add({r.right(), r.y}, {r.right(), r.bottom()}, s.borders.right);
        add({r.x, r.bottom()}, {r.right(), r.bottom()}, s.borders.bottom, true);
    }

    void addRun(InlineRun r) {
        out.width_ = std::max(out.width_, r.rect.right());
        out.height_ = std::max(out.height_, r.rect.bottom());
        if (r.style.background) out.fills_.push_back({r.rect, *r.style.background});
        out.runs_.push_back(std::move(r));
    }

    std::vector<Piece> markers;

    float prepareMarker(const Block& b, float left, float minX) {
        auto str = marker(b.style);
        if (str.empty()) return 0;
        auto& p = markers.emplace_back();
        p.run.start = p.run.end = {index, 0};
        p.run.marker = true;
        p.run.altText = str;
        shaper.style(p, b, nullptr);
        shaper.shape(p, str);
        float needed = p.run.rect.width + shaper.base * .3f;
        p.run.rect.x = std::max(minX, left - needed);
        return std::max(0.f, needed - (left - minX));
    }

    void addMarkers(float baseline) {
        for (auto& p : markers) {
            p.run.baseline = baseline;
            p.run.rect.y = baseline - p.ascent;
            out.runMetrics_.push_back({p.ascent, 0});
            addRun(std::move(p.run));
        }
        markers.clear();
    }

    void measureLine(const LineBox& line, RichLayout::LineMetrics& metrics) const {
        metrics.top = line.rect.y;
        metrics.bottom = line.rect.bottom();
        for (auto j = line.firstRun; j < line.firstRun + line.runCount; ++j) {
            const auto& r = out.runs_[j].rect;
            metrics.top = std::min(metrics.top, r.y);
            metrics.bottom = std::max(metrics.bottom, r.bottom());
        }
    }

    void commit(Row& row, Lane lane, float& y, bool justify) {
        float extra = std::max(0.f, lane.width - row.width);
        float x = lane.x + aligned(alignment, extra);
        float baseline = y + row.ascent;
        LineBox line{{x, y, row.width, row.ascent + row.descent}, out.runs_.size()};
        addMarkers(baseline);
        float gap = 0;
        if (justify && alignment == TextAlign::Justify) {
            auto count = std::count_if(row.pieces.begin(), row.pieces.end(), [](auto& p) { return p.breakAfter; });
            if (count > 1) gap = extra / float(count - 1);
        }
        for (auto i : row.visual()) {
            auto& p = row.pieces[i];
            auto& r = p.run;
            r.start.blockIndex = r.end.blockIndex = index;
            r.rect.x = x;
            r.baseline = baseline + p.shift;
            r.rect.y = r.baseline - p.ascent;
            line.rect.width = r.rect.right() - line.rect.x;
            x = r.rect.right() + (p.breakAfter ? gap : 0);
            out.runMetrics_.push_back({p.ascent, p.shift});
            addRun(std::move(r));
        }
        line.runCount = out.runs_.size() - line.firstRun;
        out.lineMetrics_.push_back({row.ascent, 0, 0});
        measureLine(line, out.lineMetrics_.back());
        out.lines_.push_back(line);
        y += line.rect.height;
        row = {};
    }

    // Emergency wrap only at extended grapheme boundaries.
    void split(const Block& b, const Flow& flow, const Piece& p, Row& row, Lane& lane, float& y) {
        auto start = p.run.start.utf8Offset;
        auto str = std::string_view(b.text).substr(start, p.run.end.utf8Offset - start);
        for (auto cluster : segmentGraphemes(str)) {
            Piece part{};
            part.level = p.level;
            part.shift = p.shift;
            part.run.style = p.run.style;
            part.run.fontSize = p.run.fontSize;
            part.run.start = {index, start + cluster.start_byte};
            part.run.end = {index, start + cluster.end_byte};
            shaper.shape(part, str.substr(cluster.start_byte, cluster.end_byte - cluster.start_byte));
            if (!row.pieces.empty() && row.width + part.run.rect.width > lane.width) {
                commit(row, lane, y, false);
                lane = flow.space(y, part.run.rect.width, part.run.rect.height);
            }
            row.add(std::move(part));
        }
    }

    void fitPiece(const Flow& flow, const Piece& p, float needed, Row& row, Lane& lane, float& y) {
        float height = std::max(row.ascent, p.ascent - p.shift) + std::max(row.descent, p.descent + p.shift);
        float top = y;
        auto space = flow.space(top, std::min(flow.area.width, row.width + needed), height);
        if (!row.pieces.empty() && (top != y || row.width + needed > space.width)) {
            commit(row, lane, y, true);
            space = flow.space(y, std::min(flow.area.width, needed), p.run.rect.height);
        } else y = top;
        lane = space;
    }

    float paragraph(const Block& b, const Flow& flow, float y) {
        const auto& parts = shaper.cachedPieces(b);
        Row row{};
        Lane lane = flow.area;
        bool wrap = b.kind != BlockKind::Pre;
        bool word = true;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            auto& p = parts[i];
            auto needed = word ? wordWidth(parts, i) : p.run.rect.width;
            if (wrap) fitPiece(flow, p, needed, row, lane, y);
            bool newline = p.newline;
            word = p.endsWord();
            if (wrap && p.needsSplit(lane.width))
                split(b, flow, p, row, lane, y);
            else row.add(p);
            if (newline) commit(row, lane, y, false);
        }
        ++index;
        return y;
    }

    float flex(const Block& b, Lane area, float y) {
        float gap = dimension(b.style.flexGap);
        float free = area.width - gap * float(b.children.size() - 1);
        std::size_t automatic = 0;
        for (const auto& child : b.children) {
            float explicitWidth = requested(child.style, area.width);
            free -= explicitWidth;
            if (!explicitWidth) ++automatic;
        }
        float share = free / float(std::max<std::size_t>(1, automatic));
        float bottom = y;
        for (const auto& child : b.children) {
            auto w = requested(child.style, area.width);
            w = constrained(child.style, w ? w : share);
            auto m = margins(child.style);
            auto box = block(child, {{area.x + m.left, std::max(1.f, w - m.left - m.right)}}, y + m.top);
            bottom = std::max(bottom, box.bottom() + m.bottom);
            area.x += w + gap;
        }
        return bottom;
    }

    Lane atomicLane(const Block& b, const Flow& flow, float& top, float height, float width) {
        auto m = margins(b.style);
        float needed = constrained(b.style, width);
        if (!width && !flow.shelves.empty()) needed = std::max(needed, intrinsic(shaper, b).minimum);
        return flow.space(top, needed + m.left + m.right, height);
    }

    Flow position(const Block& b, const Flow& flow, float& top, float height) {
        const auto& s = b.style;
        auto m = margins(s);
        auto width = requested(s, flow.area.width);
        bool floating = s.floatMode != FloatMode::None;
        if (floating && !width) width = std::min(flow.area.width, intrinsic(shaper, b).preferred);
        bool around = !floating && !width && wraps(b);
        auto lane = around ? flow.area : atomicLane(b, flow, top, height, width);
        float right = lane.x + lane.width;
        lane.x += m.left;
        lane.width = constrained(s, width ? width : lane.width - m.left - m.right);
        if (s.floatMode == FloatMode::Right) lane.x = right - lane.width - m.right;
        return {lane, around ? flow.shelves : std::vector<Shelf>{}};
    }

    RectF place(const Block& b, const Flow& flow, float& top, EdgeInsets outer) {
        auto placed = position(b, flow, top, 1);
        // Inline flow checks each line. For an atomic box, measure only
        // when a lower shelf can intersect it below its first pixel.
        auto lower = [top](const Shelf& s) { return s.box.y > top; };
        if (placed.shelves.empty() && std::any_of(flow.shelves.begin(), flow.shelves.end(), lower)) {
            // Bound work for nested floats. A measurement pass can
            // conservatively reserve lower shelves without probing again.
            if (measuring) {
                auto lane = position(b, flow, top, std::numeric_limits<float>::infinity());
                return block(b, std::move(lane), top + outer.top);
            }
            LayoutBuilder probe(shaper);
            probe.measuring = true;
            probe.alignment = alignment;
            auto size = probe.block(b, placed, top + outer.top);
            placed = position(b, flow, top, outer.top + size.height + outer.bottom);
        }
        return block(b, std::move(placed), top + outer.top);
    }

    using Slice = RichLayout::BlockSlice;

    static bool simpleBlock(const Block& b) {
        return b.children.empty() && b.kind != BlockKind::Table && b.style.floatMode == FloatMode::None;
    }

    Slice startSlice() const {
        return {out.lines_.size(), 0, out.runs_.size(), 0, out.fills_.size(), 0,
                out.borders_.size(), 0, out.tables_.size(), 0, index, 0};
    }

    void finishSlice(Slice slice, RectF rect, const Block& b) {
        slice.lineCount = out.lines_.size() - slice.firstLine;
        slice.runCount = out.runs_.size() - slice.firstRun;
        slice.fillCount = out.fills_.size() - slice.firstFill;
        slice.borderCount = out.borders_.size() - slice.firstBorder;
        slice.tableCount = out.tables_.size() - slice.firstTable;
        slice.textBlockCount = index - slice.firstTextBlock;
        slice.right = rect.right();
        slice.bottom = rect.bottom();
        for (auto i = slice.firstRun; i < out.runs_.size(); ++i) {
            slice.right = std::max(slice.right, out.runs_[i].rect.right());
            slice.bottom = std::max(slice.bottom, out.runs_[i].rect.bottom());
        }
        if (b.style.floatMode != FloatMode::None) out.simpleFlow_ = false;
        out.blockBounds_.push_back(rect);
        out.blockSlices_.push_back(slice);
    }

    float sequence(const std::vector<Block>& blocks, Lane area, float y, bool topLevel = false) {
        Flow flow{area};
        float margin = 0;
        for (const auto& b : blocks) {
            const auto& s = b.style;
            auto m = margins(s);
            bool floating = s.floatMode != FloatMode::None;
            // Floats clear and reserve their full margin box. Only normal
            // flow collapses margins before positioning the border box.
            auto top = flow.clear(y + (floating ? margin : collapse(margin, m.top)), s.clear);
            auto slice = startSlice();
            auto rect = place(b, flow, top, floating ? m : EdgeInsets{});
            if (topLevel) finishSlice(slice, rect, b);
            if (floating) {
                rect.x -= m.left;
                rect.width += m.left + m.right;
                rect.y = top;
                rect.height += m.top + m.bottom;
                flow.shelves.push_back({rect, s.floatMode});
            } else {
                y = rect.bottom();
                margin = m.bottom;
            }
        }
        return flow.clear(y + margin, ClearMode::Both);
    }

    float cell(Cell& c, float y, const std::vector<float>& x, const Grid& grid, bool collapsed) {
        auto& s = c.source->style;
        Inherit inherited(*this, s);
        auto pad = insets(s, collapsed ? .5f : 1.f);
        c.rect = {x[c.left], y, x[c.right] - x[c.left] - grid.spacing, 0};
        c.fill = out.fills_.size();
        out.fills_.push_back({{}, s.background.value_or(Color{0, 0, 0, 0})});
        Lane lane{c.rect.x + pad.left, std::max(1.f, c.rect.width - pad.left - pad.right)};
        return sequence(c.source->content(), lane, y + pad.top) + pad.bottom;
    }

    std::vector<float> tableCells(Grid& grid, TableBox& meta, const TableData& data) {
        std::vector<float> x{meta.rect.x + grid.spacing};
        for (float w : grid.columns) x.push_back(x.back() + w + grid.spacing);
        meta.rect.width = x.back() - meta.rect.x;
        float y = meta.rect.y + grid.spacing;
        meta.rowBottoms.resize(data.rows.size());
        std::size_t i = 0;
        bool header = true;
        std::size_t groupEnd = 0;
        for (std::size_t r = 0; r < data.rows.size(); ++r) {
            auto& bottom = meta.rowBottoms[r];
            bottom = std::max(bottom, y + 1);
            while (i < grid.cells.size() && grid.cells[i].row == r) {
                auto& c = grid.cells[i++];
                groupEnd = std::max(groupEnd, c.bottom);
                auto& last = meta.rowBottoms[c.bottom - 1];
                last = std::max(last, cell(c, y, x, grid, data.borderCollapse));
            }
            y = bottom + grid.spacing;
            header = header && data.rows[r].isHeader;
            if (header) meta.headerBottom = bottom;
            else if (r + 1 >= groupEnd) meta.groupBottoms.push_back(bottom);
        }
        meta.rect.height = y - meta.rect.y;
        // Keep trailing spacing on the last row's page.
        if (meta.groupBottoms.empty()) meta.groupBottoms.push_back(y);
        meta.groupBottoms.back() = meta.rect.bottom();
        return x;
    }

    RectF table(const Block& b, Lane area, float y) {
        const auto& data = b.table;
        Grid grid(data);
        auto available = std::max(1.f, area.width - grid.spacing * float(grid.columns.size() + 1));
        if (data.fixedLayout) grid.fixed(available);
        else grid.automatic(shaper, available, data.borderCollapse, requested(b.style, area.width) > 0);
        TableBox meta{};
        meta.rect = {area.x, y, 0, 0};
        auto x = tableCells(grid, meta, data);
        Edges shared;
        for (auto& c : grid.cells) {
            c.rect.height = meta.rowBottoms[c.bottom - 1] - c.rect.y;
            out.fills_[c.fill].rect = c.rect;
            meta.cells.push_back(c.rect);
            if (data.borderCollapse) shared.box(c.left, c.row, c.right, c.bottom, c.source->style.borders);
            else border(c.rect, c.source->style);
        }
        if (data.borderCollapse) {
            shared.box(0, 0, grid.columns.size(), data.rows.size(), b.style.borders);
            shared.resolve(out.borders_, x, meta);
        }
        out.tables_.push_back(std::move(meta));
        return out.tables_.back().rect;
    }

    float content(const Block& b, Flow& flow, float y) {
        if (b.kind == BlockKind::Table) {
            auto box = table(b, flow.area, y);
            flow.area.width = box.width;
            return box.bottom();
        }
        if (b.kind == BlockKind::Hr) {
            out.fills_.push_back({{flow.area.x, y, flow.area.width, 1}, {128, 128, 128}});
            ++index;
            return y + 1;
        }
        if (!b.text.empty() || b.children.empty()) y = paragraph(b, flow, y);
        if (b.children.empty()) return y;
        if (b.style.flexRow) return flex(b, flow.area, y);
        return sequence(b.children, flow.area, y);
    }

    RectF block(const Block& b, Flow flow, float y) {
        Inherit inherited(*this, b.style);
        bool tableBlock = b.kind == BlockKind::Table;
        bool collapsed = tableBlock && b.table.borderCollapse;
        auto pad = insets(b.style, collapsed ? .5f : 1.f);
        auto firstLine = out.lines_.size(), firstBorder = out.borders_.size();
        auto pending = markers.size();
        float minX = flow.area.x + pad.left;
        pad.left += indent(b, shaper.base);
        pad.left += prepareMarker(b, flow.area.x + pad.left, minX);
        RectF rect{flow.area.x, y, flow.area.width, 0};
        auto fill = out.fills_.size();
        if (b.style.background) out.fills_.push_back({{}, *b.style.background});
        flow.area.x += pad.left;
        flow.area.width = std::max(1.f, rect.width - pad.left - pad.right);
        rect.height = content(b, flow, y + pad.top) - y + pad.bottom;
        if (markers.size() > pending) markers.resize(pending);
        rect.width = flow.area.width + pad.left + pad.right;
        if (b.style.background) out.fills_[fill].rect = rect;
        if (!collapsed) border(rect, b.style);
        if (tableBlock) {
            auto& meta = out.tables_.back();
            meta.rect = rect;
            meta.groupBottoms.back() = rect.bottom();
            meta.lines = {firstLine, out.lines_.size() - firstLine};
            meta.borders = {firstBorder, out.borders_.size() - firstBorder};
            meta.fills = {fill, out.fills_.size() - fill};
        }
        out.width_ = std::max(out.width_, rect.right());
        out.height_ = std::max(out.height_, rect.bottom());
        return rect;
    }

    template<class T>
    static void splice(std::vector<T>& dst, std::size_t first, std::size_t count, std::vector<T>& src) {
        auto at = dst.begin() + first;
        const auto common = std::min(count, src.size());
        std::move(src.begin(), src.begin() + common, at);
        at += common;
        if (count > common) dst.erase(at, at + (count - common));
        if (src.size() > common)
            dst.insert(at, std::make_move_iterator(src.begin() + common), std::make_move_iterator(src.end()));
    }

    void replaceSlice(RichLayout& dst, std::size_t k) {
        auto& old = dst.blockSlices_[k];
        auto next = out.blockSlices_.front();
        for (auto& line : out.lines_) line.firstRun += old.firstRun;
        splice(dst.lines_, old.firstLine, old.lineCount, out.lines_);
        splice(dst.lineMetrics_, old.firstLine, old.lineCount, out.lineMetrics_);
        splice(dst.runs_, old.firstRun, old.runCount, out.runs_);
        splice(dst.runMetrics_, old.firstRun, old.runCount, out.runMetrics_);
        splice(dst.fills_, old.firstFill, old.fillCount, out.fills_);
        splice(dst.borders_, old.firstBorder, old.borderCount, out.borders_);
        for (auto& tbl : out.tables_) {
            tbl.lines.first += old.firstLine;
            tbl.fills.first += old.firstFill;
            tbl.borders.first += old.firstBorder;
        }
        splice(dst.tables_, old.firstTable, old.tableCount, out.tables_);
        next.firstLine = old.firstLine;
        next.firstRun = old.firstRun;
        next.firstFill = old.firstFill;
        next.firstBorder = old.firstBorder;
        next.firstTable = old.firstTable;
        old = next;
        dst.blockBounds_[k] = out.blockBounds_.front();
    }

    void moveLine(std::size_t i, float y, std::size_t& fill, Slice& slice) {
        auto& line = out.lines_[i];
        line.rect.y = y;
        auto& metrics = out.lineMetrics_[i];
        const float baseline = y + metrics.ascent;
        metrics.top = y;
        metrics.bottom = line.rect.bottom();
        for (auto j = line.firstRun; j < line.firstRun + line.runCount; ++j) {
            auto& r = out.runs_[j];
            r.baseline = baseline + out.runMetrics_[j].shift;
            r.rect.y = r.baseline - out.runMetrics_[j].ascent;
            metrics.top = std::min(metrics.top, r.rect.y);
            metrics.bottom = std::max(metrics.bottom, r.rect.bottom());
            slice.bottom = std::max(slice.bottom, r.rect.bottom());
            if (r.style.background) out.fills_[fill++].rect = r.rect;
        }
    }

    void moveBlock(std::size_t k, const Block& b, float top) {
        auto& slice = out.blockSlices_[k];
        auto& rect = out.blockBounds_[k];
        rect.y = top;
        auto pad = insets(b.style);
        float y = top + pad.top;
        auto fill = slice.firstFill + b.style.background.has_value();
        slice.bottom = 0;
        if (b.kind == BlockKind::Hr) {
            out.fills_[fill].rect.y = y;
            y += 1;
        }
        for (auto i = slice.firstLine; i < slice.firstLine + slice.lineCount; ++i) {
            moveLine(i, y, fill, slice);
            y += out.lines_[i].rect.height;
        }
        rect.height = y - top + pad.bottom;
        slice.bottom = std::max(slice.bottom, rect.bottom());
        if (b.style.background) out.fills_[slice.firstFill].rect = rect;
        for (auto i = slice.firstBorder; i < slice.firstBorder + slice.borderCount; ++i) {
            auto& edge = out.borders_[i];
            edge.from.y = edge.bottomEdge ? rect.bottom() : top;
            edge.to.y = edge.from.x == edge.to.x ? rect.bottom() : edge.from.y;
        }
    }

    static float blockTop(const RichLayout& layout, const RichDocument& doc, std::size_t k) {
        float y = k ? layout.blockBounds_[k - 1].bottom() : 0;
        float margin = k ? margins(doc.blocks[k - 1].style).bottom : 0;
        return y + collapse(margin, margins(doc.blocks[k].style).top);
    }

    static void shiftTable(TableBox& table, float dy) {
        if (table.headerBottom > table.rect.y) table.headerBottom += dy;
        table.rect.y += dy;
        for (float& bottom : table.rowBottoms) bottom += dy;
        for (auto& cell : table.cells) cell.y += dy;
        for (float& bottom : table.groupBottoms) bottom += dy;
    }

    void translateBlock(std::size_t k, float top) {
        auto& slice = out.blockSlices_[k];
        auto& rect = out.blockBounds_[k];
        const float dy = top - rect.y;
        rect.y = top;
        slice.bottom += dy;
        for (auto i = slice.firstLine; i < slice.firstLine + slice.lineCount; ++i) {
            out.lines_[i].rect.y += dy;
            out.lineMetrics_[i].top += dy;
            out.lineMetrics_[i].bottom += dy;
        }
        for (auto i = slice.firstRun; i < slice.firstRun + slice.runCount; ++i) {
            out.runs_[i].rect.y += dy;
            out.runs_[i].baseline += dy;
        }
        for (auto i = slice.firstFill; i < slice.firstFill + slice.fillCount; ++i)
            out.fills_[i].rect.y += dy;
        for (auto i = slice.firstBorder; i < slice.firstBorder + slice.borderCount; ++i) {
            out.borders_[i].from.y += dy;
            out.borders_[i].to.y += dy;
        }
        for (auto i = slice.firstTable; i < slice.firstTable + slice.tableCount; ++i)
            shiftTable(out.tables_[i], dy);
    }

    void rebaseSlice(const Slice& prev, Slice& s) {
        const auto oldLine = s.firstLine, oldRun = s.firstRun;
        const auto oldFill = s.firstFill, oldBorder = s.firstBorder;
        s.firstLine = prev.firstLine + prev.lineCount;
        s.firstRun = prev.firstRun + prev.runCount;
        s.firstFill = prev.firstFill + prev.fillCount;
        s.firstBorder = prev.firstBorder + prev.borderCount;
        s.firstTable = prev.firstTable + prev.tableCount;
        if (s.firstRun != oldRun) {
            for (auto i = s.firstLine; i < s.firstLine + s.lineCount; ++i)
                out.lines_[i].firstRun = out.lines_[i].firstRun - oldRun + s.firstRun;
        }
        for (auto i = s.firstTable; i < s.firstTable + s.tableCount; ++i) {
            auto& tbl = out.tables_[i];
            tbl.lines.first = tbl.lines.first - oldLine + s.firstLine;
            tbl.fills.first = tbl.fills.first - oldFill + s.firstFill;
            tbl.borders.first = tbl.borders.first - oldBorder + s.firstBorder;
        }
    }

    void shiftFollowing(const RichDocument& doc, std::size_t k) {
        for (++k; k < doc.blocks.size(); ++k) {
            rebaseSlice(out.blockSlices_[k - 1], out.blockSlices_[k]);
            auto top = blockTop(out, doc, k);
            if (top == out.blockBounds_[k].y) continue;
            if (simpleBlock(doc.blocks[k])) moveBlock(k, doc.blocks[k], top);
            else translateBlock(k, top);
        }
        out.width_ = out.viewportWidth_;
        out.height_ = std::max(0.f, out.blockBounds_.back().bottom() + margins(doc.blocks.back().style).bottom);
        for (const auto& s : out.blockSlices_) {
            out.width_ = std::max(out.width_, s.right);
            out.height_ = std::max(out.height_, s.bottom);
        }
    }

    static void collectTableText(const TableData& data, std::vector<std::string_view>& texts,
                                 std::vector<char>& seps, char sep) {
        const auto first = texts.size();
        for (const auto& row : data.rows) {
            char cellSep = '\n';
            for (const auto& cell : row.cells) {
                for (const auto& cb : cell.content()) {
                    collectBlockText(cb, texts, seps, cellSep);
                    cellSep = '\n';
                }
                cellSep = '\t';
            }
        }
        if (first < seps.size()) seps[first] = sep;
    }

    static void collectBlockText(const Block& b, std::vector<std::string_view>& texts,
                                 std::vector<char>& seps, char sep) {
        if (b.kind == BlockKind::Table) return collectTableText(b.table, texts, seps, sep);
        if (!b.text.empty() || b.children.empty()) {
            texts.push_back(b.text);
            seps.push_back(sep);
            sep = '\n';
        }
        for (const auto& child : b.children) {
            collectBlockText(child, texts, seps, sep);
            sep = '\n';
        }
    }

    static void updateSliceText(const Block& b, RichLayout& dst, std::size_t first) {
        if (simpleBlock(b)) {
            dst.text_[first] = b.text;
            return;
        }
        std::vector<std::string_view> texts;
        std::vector<char> seps;
        collectBlockText(b, texts, seps, first ? '\n' : char{});
        for (std::size_t i = 0; i < texts.size(); ++i) {
            dst.text_[first + i] = texts[i];
            dst.separators_[first + i] = seps[i];
        }
    }

    bool sameFrame(const RichDocument& doc, float width, const RichLayout& previous) const {
        return previous.simpleFlow_ && previous.viewportWidth_ == width && previous.scale_ == shaper.scale &&
               previous.generation_ == doc.generation && previous.blockSlices_.size() == doc.blocks.size();
    }

    bool canPatch(const RichDocument& doc, float width, const RichLayout& previous, std::size_t k) const {
        return sameFrame(doc, width, previous) && k < doc.blocks.size() &&
               doc.blocks[k].style.floatMode == FloatMode::None;
    }

public:
    explicit LayoutBuilder(Shaper s) : shaper(s) {}
    RichLayout patch(const RichDocument& doc, float width, RichLayout&& previous, std::size_t k) {
        if (!canPatch(doc, width, previous, k)) return build(doc, width);
        const auto& oldSlice = previous.blockSlices_[k];
        index = oldSlice.firstTextBlock;
        auto before = startSlice();
        auto top = blockTop(previous, doc, k);
        const auto& b = doc.blocks[k];
        auto rect = place(b, Flow{{0, width}}, top, {});
        finishSlice(before, rect, b);
        if (out.blockSlices_.front().textBlockCount != oldSlice.textBlockCount) {
            out = {};
            index = 0;
            return build(doc, width);
        }
        updateSliceText(b, previous, oldSlice.firstTextBlock);
        replaceSlice(previous, k);
        out = std::move(previous);
        shiftFollowing(doc, k);
        out.buildIndexes();
        return std::move(out);
    }

    RichLayout build(const RichDocument& doc, float width) {
        out.generation_ = doc.generation;
        out.scale_ = shaper.scale;
        out.viewportWidth_ = out.width_ = width;
        for (auto part : doc.textBlocks()) {
            out.text_.push_back(part.block->text);
            out.separators_.push_back(part.separator);
        }
        out.blockBounds_.reserve(doc.blocks.size());
        float bottom = sequence(doc.blocks, {0, width}, 0, true);
        out.height_ = std::max(out.height_, bottom);
        out.buildIndexes();
        return std::move(out);
    }
};

RichLayout detail::layoutCached(const RichDocument& doc, const FontCollection& fonts, float width,
                                float base, float scale, DocumentImageCache* images,
                                const FontCollection* monospace, RichLayoutCache& cache) {
    const float clampedBase = std::clamp(dimension(base), 1.f, 512.f);
    const float clampedScale = std::clamp(dimension(scale), .125f, 16.f);
    cache.sync(doc, fonts, monospace, images, clampedBase, clampedScale);
    Shaper shaper{fonts, monospace, images, doc.generation, clampedBase, clampedScale, &cache};
    return LayoutBuilder(shaper).build(doc, std::max(1.f, dimension(width)));
}

RichLayout detail::layoutCachedPatch(const RichDocument& doc, const FontCollection& fonts, float width,
                                     float base, float scale, DocumentImageCache* images,
                                     const FontCollection* mono, RichLayoutCache& cache,
                                     RichLayout&& previous, std::size_t block) {
    const float clampedBase = std::clamp(dimension(base), 1.f, 512.f);
    const float clampedScale = std::clamp(dimension(scale), .125f, 16.f);
    const bool reuse = cache.matchesFonts(fonts, mono, clampedBase, clampedScale) && cache.matchesDoc(doc, images);
    cache.clear(false);
    if (!reuse) return layoutCached(doc, fonts, width, clampedBase, clampedScale, images, mono, cache);
    cache.sync(doc, fonts, mono, images, clampedBase, clampedScale);
    Shaper shaper{fonts, mono, images, doc.generation, clampedBase, clampedScale, &cache};
    return LayoutBuilder(shaper).patch(doc, std::max(1.f, dimension(width)), std::move(previous), block);
}

RichLayout RichLayoutEngine::layout(const RichDocument& doc, const FontCollection& fonts, float width,
                                    float base, float scale, DocumentImageCache* images,
                                    const FontCollection* monospace) {
    detail::RichLayoutCache cache;
    return detail::layoutCached(doc, fonts, width, base, scale, images, monospace, cache);
}

RectF tileRect(RectF r, const DocumentImageCache::Entry& entry, const DocumentImageCache::Tile& tile) {
    if (!entry.width || !entry.height) return {};
    float sx = r.width / float(entry.width), sy = r.height / float(entry.height);
    return {r.x + sx * tile.x, r.y + sy * tile.y, sx * tile.image.width, sy * tile.image.height};
}

std::string_view RichLayout::text(std::size_t index) const {
    if (index >= text_.size()) return {};
    return text_[index];
}

DocPos RichLayout::end() const {
    if (text_.empty()) return {};
    return {text_.size() - 1, text_.back().size()};
}

void detail::VerticalIndex::add(float top, float bottom) {
    minTop.push_back(top);
    maxBottom.push_back(maxBottom.empty() ? bottom : std::max(bottom, maxBottom.back()));
}

void detail::VerticalIndex::finish() {
    for (auto i = minTop.size(); i > 1; --i)
        minTop[i - 2] = std::min(minTop[i - 2], minTop[i - 1]);
}

TableBox::Range detail::VerticalIndex::range(float top, float bottom) const {
    auto first = std::lower_bound(maxBottom.begin(), maxBottom.end(), top) - maxBottom.begin();
    auto last = std::upper_bound(minTop.begin(), minTop.end(), bottom) - minTop.begin();
    return {std::size_t(first), std::size_t(std::max(first, last) - first)};
}

void RichLayout::buildIndexes() {
    auto reset = [](detail::VerticalIndex& v) {
        v.maxBottom.clear();
        v.minTop.clear();
    };
    reset(lineMaxBottom_);
    reset(paintLines_);
    reset(fillIndex_);
    reset(borderIndex_);
    textBlockFirstRun_.assign(text_.size(), runs_.size());
    textBlockRunCount_.assign(text_.size(), 0);
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        const auto& line = lines_[i];
        lineMaxBottom_.add(line.rect.y, line.rect.bottom());
        paintLines_.add(lineMetrics_[i].top, lineMetrics_[i].bottom);
        // Every committed line ends in a paragraph run, even for empty
        // paragraphs. Leading markers can belong to an enclosing wrapper.
        if (!line.runCount) continue;
        auto stop = line.firstRun + line.runCount;
        auto block = runs_[stop - 1].start.blockIndex;
        auto& first = textBlockFirstRun_[block];
        first = std::min(first, line.firstRun);
        textBlockRunCount_[block] = stop - first;
    }
    for (const auto& f : fills_) fillIndex_.add(f.rect.y, f.rect.bottom());
    for (const auto& b : borders_) borderIndex_.add(b.from.y - b.edge.width / 2, b.to.y + b.edge.width / 2);
    lineMaxBottom_.finish();
    paintLines_.finish();
    fillIndex_.finish();
    borderIndex_.finish();
}

std::span<const InlineRun> RichLayout::visibleRuns(float top, float bottom) const {
    auto [first, count] = paintLines_.range(top, bottom);
    if (!count) return {};
    const auto& last = lines_[first + count - 1];
    const auto start = lines_[first].firstRun;
    return std::span(runs_).subspan(start, last.firstRun + last.runCount - start);
}

const InlineRun* RichLayout::caretRun(DocPos p, const LineBox** active) const {
    if (p.blockIndex >= textBlockFirstRun_.size()) return nullptr;
    const auto start = textBlockFirstRun_[p.blockIndex];
    const auto stop = start + textBlockRunCount_[p.blockIndex];
    const InlineRun* match = nullptr;
    for (auto j = start; j < stop; ++j) {
        const auto& r = runs_[j];
        if (r.marker || p < r.start || p > r.end) continue;
        match = &r;
        if (p < r.end) break;
    }
    if (match && active) {
        const auto index = std::size_t(match - runs_.data());
        auto it = std::upper_bound(lines_.begin(), lines_.end(), index,
                                   [](auto n, const LineBox& line) { return n < line.firstRun; });
        *active = &*std::prev(it);
    }
    return match;
}

namespace {
TableBox::Range nearestLines(const detail::VerticalIndex& index, float y) {
    auto [first, count] = index.range(y, y);
    // In a gap include all ties on either side. With overlapping source
    // order the candidate interval can be nonempty even inside a gap.
    auto last = first + count;
    float above = first ? index.maxBottom[first - 1] : y;
    float below = last < index.minTop.size() ? index.minTop[last] : y;
    return index.range(above, below);
}
} // namespace

DocPos RichLayout::hitTest(PointF point) const {
    auto best = std::pair{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()};
    const InlineRun* match = nullptr;
    auto [first, count] = nearestLines(lineMaxBottom_, point.y);
    for (const auto& line : std::span(lines_).subspan(first, count)) {
        float dy = std::max({0.f, line.rect.y - point.y, point.y - line.rect.bottom()});
        if (dy > best.first) continue;
        for (std::size_t i = 0; i < line.runCount; ++i) {
            const auto& r = runs_[line.firstRun + i];
            float dx = std::max({0.f, r.rect.x - point.x, point.x - r.rect.right()});
            auto distance = std::pair{dy, dx};
            if (distance >= best) continue;
            best = distance;
            match = &r;
        }
    }
    if (!match) return {};
    if (match->marker) return match->start;
    float x = point.x - match->rect.x;
    if (match->image) return x < match->rect.width / 2 ? match->start : match->end;
    auto pos = match->start;
    pos.utf8Offset += match->shaped.hitTest(x * scale_);
    return pos;
}

std::string RichLayout::linkAt(PointF point) const {
    const auto visible = visibleRuns(point.y, point.y);
    for (auto it = visible.rbegin(); it != visible.rend(); ++it) {
        const auto& r = *it;
        if (r.style.href.empty()) continue;
        auto b = r.rect;
        if (point.x >= b.x && point.x < b.right() && point.y >= b.y && point.y < b.bottom())
            return r.style.href;
    }
    return {};
}

namespace {

void appendSelection(std::vector<RectF>& rects, const InlineRun& r, DocPos a, DocPos b, float scale) {
    if (r.marker || r.start >= b || r.end <= a) return;
    if (r.image) {
        rects.push_back(r.rect);
        return;
    }
    auto first = std::max(a, r.start).utf8Offset - r.start.utf8Offset;
    auto last = std::min(b, r.end).utf8Offset - r.start.utf8Offset;
    for (auto span : r.shaped.selectionRects(first, last)) {
        RectF rect{r.rect.x + float(span.x0) / scale, r.rect.y, float(span.width()) / scale, r.rect.height};
        if (!rects.empty() && rects.back().y == rect.y && rects.back().height == rect.height &&
            std::abs(rects.back().right() - rect.x) < .01f)
            rects.back().width += rect.width;
        else rects.push_back(rect);
    }
}

std::size_t boundary(std::string_view text, std::size_t offset) {
    offset = std::min(offset, text.size());
    while (offset && offset < text.size() && (text[offset] & 0xc0) == 0x80) --offset;
    return offset;
}

struct Folded {
    std::string bytes;
    std::vector<std::size_t> offsets;
    bool boundary(std::size_t pos) const {
        return !pos || offsets[pos] != offsets[pos - 1];
    }
    explicit Folded(std::string_view source) {
        bytes.reserve(source.size());
        offsets.reserve(source.size() + 1);
        for (std::size_t i = 0; i < source.size();) {
            const char c = source[i];
            if (static_cast<unsigned char>(c) < 128) {
                bytes += c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c;
                offsets.push_back(i++);
                continue;
            }
            auto next = decodeUtf8(source, i).next_byte;
            auto scalar = source.substr(i, next - i);
            bytes += core::caseFold(scalar);
            offsets.resize(bytes.size(), i);
            i = next;
        }
        offsets.push_back(source.size());
    }
};

} // namespace

std::string RichLayout::selectedPlainText(DocPos a, DocPos b) const {
    if (b < a) std::swap(a, b);
    b = std::min(end(), b);
    std::string selected;
    for (auto i = a.blockIndex; i < text_.size() && i <= b.blockIndex; ++i) {
        if (i > a.blockIndex) selected += separators_[i];
        auto first = i == a.blockIndex ? boundary(text_[i], a.utf8Offset) : 0;
        auto last = i == b.blockIndex ? boundary(text_[i], b.utf8Offset) : text_[i].size();
        if (last > first) selected += text(i).substr(first, last - first);
    }
    return selected;
}

std::vector<RectF> RichLayout::selectionRects(DocPos a, DocPos b) const {
    if (b < a) std::swap(a, b);
    std::vector<RectF> result;
    if (a == b) return result;
    for (auto i = a.blockIndex; i < textBlockFirstRun_.size() && i <= b.blockIndex; ++i) {
        auto runs = std::span(runs_).subspan(textBlockFirstRun_[i], textBlockRunCount_[i]);
        for (const auto& r : runs) appendSelection(result, r, a, b, scale_);
    }
    return result;
}

std::vector<RectF> RichLayout::visibleSelection(DocPos a, DocPos b, std::span<const InlineRun> runs) const {
    if (a == b) return {};
    if (b < a) std::swap(a, b);
    std::vector<RectF> result;
    for (const auto& r : runs) appendSelection(result, r, a, b, scale_);
    return result;
}

std::vector<FindMatch> RichLayout::findText(std::string_view query) const {
    if (!core::isValidUtf8(query)) return {};
    auto needle = core::caseFold(query);
    if (needle.empty()) return {};
    std::vector<FindMatch> matches;
    for (std::size_t i = 0; i < text_.size(); ++i) {
        Folded source(text_[i]);
        std::size_t pos = 0;
        while ((pos = source.bytes.find(needle, pos)) != std::string::npos) {
            auto end = pos + needle.size();
            if (source.boundary(pos) && source.boundary(end)) {
                matches.push_back({{i, source.offsets[pos]}, {i, source.offsets[end]}, {}});
                pos = end;
            } else ++pos;
        }
    }
    for (const auto& r : runs_) {
        auto it = std::lower_bound(matches.begin(), matches.end(), r.start,
                                   [](const auto& m, DocPos p) { return m.end <= p; });
        for (; it != matches.end() && it->start < r.end; ++it)
            appendSelection(it->rects, r, it->start, it->end, scale_);
    }
    return matches;
}

} // namespace nuski::richtext
