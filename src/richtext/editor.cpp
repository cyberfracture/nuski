// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/richtext/editor.h>
#include <nuski/core/json.h>
#include <nuski/core/unicode_norm.h>
#include <nuski/richtext/document_view.h>
#include <nuski/ui/ui_context.h>
#include "../ui/editor_input.h"
#include "../ui/vertical_bar.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace nuski::richtext {
namespace {
using window::Key;
using Blocks = std::vector<Block>;
constexpr std::size_t maxRows = 100, maxCols = 20, maxPaste = 256 * 1024;
constexpr std::size_t maxParts = 16384;

bool protectedTable(const TableData& data) {
    if (data.rows.size() > maxRows) return true;
    for (const auto& row : data.rows) {
        if (row.cells.size() > maxCols) return true;
        for (const auto& cell : row.cells)
            if (cell.colSpan != 1 || cell.rowSpan != 1) return true;
    }
    return false;
}

struct Cell {
    TableData* table{};
    std::size_t row{}, col{};
    bool locked{};
};

struct Location {
    Blocks* parent;
    std::size_t index;
    Cell cell;
    std::size_t structuralFills{};
    std::size_t plainOffset{};
    std::size_t top{};

    const Block& read() const {
        if (parent->empty()) return cell.table->rows[cell.row].cells[cell.col].content().front();
        return (*parent)[index];
    }

    Block& write() const {
        if (parent->empty()) parent->emplace_back();
        return (*parent)[index];
    }
};

// Mirror RichDocument::textBlocks without materializing empty cells on read.
// Locations are rebuilt after every structural change, never stored in history.
struct Index {
    std::vector<Location> entries;
    // Layout emits block backgrounds, cell backgrounds and rules in tree
    // order. Inline backgrounds are counted separately once runs exist.
    std::size_t fills{}, top{};
    Blocks* root{};

    void visit(Blocks& blocks, Cell cell = {}) {
        if (!root) root = &blocks;
        for (std::size_t i = 0; i < blocks.size(); ++i) {
            if (&blocks == root) top = i;
            auto& b = blocks[i];
            if (b.style.background) ++fills;
            if (b.kind == BlockKind::Table) {
                table(b.table, cell.locked);
                continue;
            }
            if (!b.text.empty() || b.children.empty()) entries.push_back({&blocks, i, cell, fills, 0, top});
            if (b.kind == BlockKind::Hr) ++fills;
            visit(b.children, cell);
        }
    }

    void table(TableData& data, bool locked) {
        locked = locked || protectedTable(data);
        for (std::size_t r = 0; r < data.rows.size(); ++r) {
            auto& row = data.rows[r];
            for (std::size_t c = 0; c < row.cells.size(); ++c) {
                ++fills;
                auto& blocks = row.cells[c].blocks;
                Cell cell{&data, r, c, locked};
                if (blocks.empty())
                    entries.push_back({&blocks, 0, cell, fills, 0, top});
                else
                    visit(blocks, cell);
            }
        }
    }
};

auto properties(const InlineStyle& s) {
    return std::tie(s.bold, s.italic, s.underline, s.strike, s.monospace, s.fontSizePx, s.foreground,
                    s.background, s.href, s.fontFamily, s.verticalAlign);
}

void appendSpan(Block& b, InlineSpan span) {
    if (!span.length) return;
    if (!span.isImage && properties(span.style) == properties(InlineStyle{})) return;
    if (!b.spans.empty() && !span.isImage) {
        auto& last = b.spans.back();
        if (!last.isImage && last.start + last.length == span.start &&
            properties(last.style) == properties(span.style)) {
            last.length += span.length;
            return;
        }
    }
    b.spans.push_back(std::move(span));
}

const InlineSpan* spanAt(const Block& b, std::size_t byte) {
    for (const auto& span : b.spans)
        if (span.start <= byte && byte < span.start + span.length) return &span;
    return nullptr;
}

InlineStyle styleAt(const Block& b, std::size_t byte) {
    auto span = spanAt(b, byte);
    return span ? span->style : InlineStyle{};
}

using Change = std::function<void(InlineStyle&)>;

// Copy both styled runs and implicit unstyled gaps, keeping image metadata.
void appendSlice(Block& dst, const Block& src, std::size_t from, std::size_t to, const Change& change = {}) {
    auto append = [&](InlineSpan part, std::size_t end) {
        part.start = dst.text.size();
        part.length = end - from;
        dst.text.append(src.text, from, part.length);
        if (change) change(part.style);
        appendSpan(dst, std::move(part));
        from = end;
    };
    for (const auto& span : src.spans) {
        if (span.start >= to) break;
        if (span.start + span.length <= from) continue;
        if (from < span.start) append({}, span.start);
        append(span, std::min(to, span.start + span.length));
    }
    if (from < to) append({}, to);
}

Block slice(const Block& b, std::size_t start, std::size_t end) {
    Block part;
    part.kind = b.kind;
    part.style = b.style;
    appendSlice(part, b, start, end);
    return part;
}

Block styled(std::string text, InlineStyle style) {
    Block b;
    b.text = std::move(text);
    InlineSpan span{};
    span.length = b.text.size();
    span.style = std::move(style);
    appendSpan(b, std::move(span));
    return b;
}

RichDocument paragraphs(std::string_view text, const InlineStyle& style = {}) {
    RichDocument doc;
    std::size_t start = 0;
    for (;;) {
        auto end = text.find('\n', start);
        doc.blocks.push_back(styled(std::string(text.substr(start, end - start)), style));
        if (end == text.npos) return doc;
        start = end + 1;
    }
}

bool allowedScalar(char32_t cp, std::size_t length) {
    if (cp == 0xfffd && length == 1) return false;
    return cp == '\n' || cp == '\t' || (cp >= 32 && (cp < 127 || cp >= 160));
}

std::string clean(std::string_view text, std::vector<std::size_t>* offsets = nullptr) {
    std::string out;
    if (offsets) offsets->assign(text.size() + 1, std::string::npos);
    for (std::size_t i = 0; i < text.size();) {
        if (offsets) (*offsets)[i] = out.size();
        auto [cp, next] = gfx::decodeUtf8(text, i);
        if (cp == '\r') {
            if (next == text.size() || text[next] != '\n') out += '\n';
        } else if (allowedScalar(cp, next - i))
            out.append(text.substr(i, next - i));
        i = next;
    }
    if (offsets) offsets->back() = out.size();
    return out;
}

float dimension(float n) { return std::isfinite(n) ? std::clamp(n, 0.f, 4096.f) : 0; }

struct PasteBudget {
    std::size_t bytes = maxPaste, parts = maxParts;

    void charge(std::size_t size) {
        if (size > bytes || !parts) throw std::invalid_argument("Paste limit");
        bytes -= size;
        --parts;
    }

    void metadata(std::string& field) {
        if (field.empty()) return;
        charge(field.size());
        field = clean(field);
        std::erase_if(field, [](char ch) { return ch == '\n' || ch == '\t'; });
    }

    void span(InlineSpan& s, const std::vector<std::size_t>& map) {
        charge(0);
        if (s.start >= map.size() || s.length >= map.size() - s.start)
            throw std::invalid_argument("Invalid clipboard range");
        auto end = map[s.start + s.length];
        s.start = map[s.start];
        if (end == std::string::npos || s.start == std::string::npos)
            throw std::invalid_argument("Invalid clipboard boundary");
        s.length = end - s.start;
        metadata(s.style.href);
        metadata(s.style.fontFamily);
        metadata(s.imageKey);
        metadata(s.altText);
        s.style.fontSizePx = dimension(s.style.fontSizePx);
        s.imgWidth = dimension(s.imgWidth);
        s.imgHeight = dimension(s.imgHeight);
    }

    void sanitize(Blocks& blocks, std::size_t depth = 1) {
        for (auto& b : blocks) {
            if (depth > RichDocument::maxDepth) throw std::invalid_argument("Paste depth");
            charge(b.text.size());
            std::vector<std::size_t> map;
            b.text = clean(b.text, &map);
            for (auto& s : b.spans) span(s, map);
            std::erase_if(b.spans, [](const auto& s) { return !s.length; });
            sanitize(b.children, depth + 1);
            for (auto& row : b.table.rows) {
                charge(0);
                for (auto& cell : row.cells) {
                    charge(0);
                    sanitize(cell.blocks, depth + 1);
                }
            }
        }
    }
};

std::vector<std::size_t> stops(const Block& b) {
    auto offsets = gfx::graphemeBreakOffsets(b.text);
    if (offsets.empty()) offsets.push_back(0);
    if (!b.spans.empty()) {
        auto span = b.spans.begin();
        std::erase_if(offsets, [&](auto pos) {
            while (span != b.spans.end() && span->start + span->length <= pos) ++span;
            return span != b.spans.end() && span->isImage && pos > span->start;
        });
    }
    return offsets;
}

bool word(std::string_view text, std::size_t offset) {
    auto cp = gfx::decodeUtf8(text, offset).codepoint;
    return cp == '_' || core::isLetterOrNumber(cp);
}

// Adjacent ASCII scalars always break except CR/LF. Delegate other boundaries
// to the Unicode segmenter, including combining marks and regional indicators.
bool asciiBreak(std::string_view text, std::size_t at) {
    if (!at || at >= text.size()) return true;
    return static_cast<unsigned char>(text[at - 1]) < 128 && static_cast<unsigned char>(text[at]) < 128 &&
           !(text[at - 1] == '\r' && text[at] == '\n');
}

std::size_t cluster(const Block& b, std::size_t at, bool forward) {
    if (forward) {
        if (at >= b.text.size()) return b.text.size();
        at = asciiBreak(b.text, at + 1) ? at + 1 : gfx::nextGraphemeCluster(b.text, at);
    } else {
        if (!at) return 0;
        at = asciiBreak(b.text, at - 1) ? at - 1 : gfx::prevGraphemeCluster(b.text, at);
    }
    if (auto span = spanAt(b, at); span && span->isImage && at > span->start)
        return forward ? span->start + span->length : span->start;
    return at;
}

std::size_t previousWord(const Block& b, std::size_t at) {
    while (at && !word(b.text, cluster(b, at, false))) at = cluster(b, at, false);
    while (at && word(b.text, cluster(b, at, false))) at = cluster(b, at, false);
    return at;
}

std::size_t jump(const Block& b, std::size_t at, bool forward, bool byWord) {
    if (!byWord) return cluster(b, at, forward);
    if (!forward) return previousWord(b, at);
    while (at < b.text.size() && word(b.text, at)) at = cluster(b, at, true);
    while (at < b.text.size() && !word(b.text, at)) at = cluster(b, at, true);
    return at;
}

struct Selection {
    DocPos anchor{}, caret{};
    InlineStyle style;
    bool plain{};
};

struct EditState : Selection {
    RichDocument doc;
};

std::size_t styleBytes(const InlineStyle& style) {
    return style.href.capacity() + style.fontFamily.capacity() + 2;
}

std::size_t blockBytes(const Blocks& blocks) {
    auto bytes = blocks.capacity() * sizeof(Block);
    for (const auto& b : blocks) {
        bytes += b.text.capacity() + 1 + b.spans.capacity() * sizeof(InlineSpan);
        for (const auto& span : b.spans)
            bytes += styleBytes(span.style) + span.imageKey.capacity() + span.altText.capacity() + 2;
        bytes += blockBytes(b.children) + b.table.rows.capacity() * sizeof(TableRow);
        for (const auto& row : b.table.rows) {
            bytes += row.cells.capacity() * sizeof(TableCell);
            for (const auto& cell : row.cells) bytes += blockBytes(cell.blocks);
        }
    }
    return bytes;
}

void replaceBlocks(Blocks& blocks, std::size_t first, std::size_t count, Blocks parts) {
    if (count == parts.size()) {
        std::move(parts.begin(), parts.end(), blocks.begin() + first);
        return;
    }
    auto at = blocks.erase(blocks.begin() + first, blocks.begin() + first + count);
    blocks.insert(at, std::make_move_iterator(parts.begin()), std::make_move_iterator(parts.end()));
}

struct Delta {
    std::size_t first{}, outside{};
    Blocks removed, inserted;
    std::size_t prefix{}, suffix{};

    Delta(const Blocks& doc, std::size_t start, std::size_t count)
        : first(start), outside(doc.size() - count), removed(doc.begin() + start, doc.begin() + start + count) {}

    bool single() const { return removed.size() == 1 && inserted.size() == 1; }

    std::size_t bytes() const { return blockBytes(removed) + blockBytes(inserted); }

    bool adjacent(const Delta& next) const {
        return single() && next.single() && first == next.first &&
               (prefix == next.prefix || suffix == next.suffix);
    }

    // Keep only the first and last formatting snapshots of adjacent
    // insertions or deletions. Repeated letters can move the common prefix,
    // so use the actual trimmed boundaries to choose concatenation order.
    bool merge(Delta& next) {
        if (!adjacent(next)) return false;
        auto& a = removed.front().text;
        auto& b = inserted.front().text;
        auto& c = next.removed.front().text;
        auto& d = next.inserted.front().text;
        if (a.empty() && c.empty()) {
            if (prefix == next.prefix) d += b;
            else {
                b += d;
                d = std::move(b);
            }
        } else if (b.empty() && d.empty()) {
            if (prefix == next.prefix) a += c;
            else a.insert(0, c);
        } else return false;
        prefix = std::min(prefix, next.prefix);
        suffix = std::min(suffix, next.suffix);
        inserted = std::move(next.inserted);
        return true;
    }

    void finish(const Blocks& doc) {
        inserted.assign(doc.begin() + first, doc.begin() + first + (doc.size() - outside));
        if (!single()) return;
        auto& a = removed.front().text;
        auto& b = inserted.front().text;
        const auto n = std::min(a.size(), b.size());
        while (prefix < n && a[prefix] == b[prefix]) ++prefix;
        while (suffix < n - prefix && a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) ++suffix;
        auto trim = [&](std::string& text) {
            auto middle = text.substr(prefix, text.size() - prefix - suffix);
            text.swap(middle);
        };
        trim(a);
        trim(b);
    }

    void apply(Blocks& doc, bool redo) const {
        Blocks target = redo ? inserted : removed;
        if (prefix || suffix) {
            auto text = std::move(doc[first].text);
            text.replace(prefix, text.size() - prefix - suffix, target.front().text);
            target.front().text = std::move(text);
        }
        replaceBlocks(doc, first, doc.size() - outside, std::move(target));
    }
};

struct Pending {
    Selection selection;
    Delta change;
};

struct EditTransaction {
    Selection before, after;
    std::vector<Delta> changes;
    std::size_t payload{};

    std::size_t bytes() const {
        return sizeof(*this) + styleBytes(before.style) + styleBytes(after.style) +
               changes.capacity() * sizeof(Delta) + payload;
    }

    void append(Delta delta, const Selection& selection, bool join) {
        after = selection;
        if (join && !changes.empty()) {
            const auto old = changes.back().bytes();
            if (changes.back().merge(delta)) {
                payload = payload - old + changes.back().bytes();
                return;
            }
        }
        payload += delta.bytes();
        changes.push_back(std::move(delta));
    }

    std::optional<std::size_t> dirty() const {
        auto first = changes.front().first;
        for (const auto& d : changes)
            if (!d.single() || d.first != first) return {};
        return first;
    }
};

enum class EditRun { None, Typing, Backspace, Delete };

struct History {
    std::deque<EditTransaction> past, future;
    std::size_t bytes{};
    EditRun run{};
    Clock::Time last{};

    void trim() {
        while (!past.empty() && (bytes > 8u * 1024 * 1024 || past.size() > 256)) {
            bytes -= past.front().bytes();
            past.pop_front();
        }
    }

    bool contiguous(EditRun kind, Clock::Time now) const {
        return kind != EditRun::None && kind == run && now >= last && now - last <= Clock::Time{500};
    }

    void closeGroup(const Selection& selection) {
        if (past.empty()) return;
        bytes -= past.back().bytes();
        past.back().after = selection;
        bytes += past.back().bytes();
        trim();
    }

    void record(Pending pending, const Selection& after, EditRun kind, Clock::Time now,
                bool grouped, const std::optional<Selection>& groupStart) {
        for (const auto& tx : future) bytes -= tx.bytes();
        future.clear();
        const bool join = contiguous(kind, now);
        run = kind;
        last = now;
        if (grouped && past.empty()) return; // An oversized group was discarded.
        if (past.empty() || (!grouped && !join)) {
            past.emplace_back().before = groupStart.value_or(pending.selection);
        } else bytes -= past.back().bytes();
        past.back().append(std::move(pending.change), after, join);
        bytes += past.back().bytes();
        trim();
    }
};

struct SpellCache {
    std::string text;
    std::vector<SpellRange> ranges;
};

TableCell emptyCell() {
    TableCell cell;
    Border edge{1, {145, 145, 145}, BorderStyle::Solid};
    cell.style.borders = {edge, edge, edge, edge};
    cell.style.padding = {4, 2, 4, 2};
    return cell;
}

bool simple(const Block& b) {
    return b.kind != BlockKind::Table && b.kind != BlockKind::Hr && b.children.empty();
}

void listStyle(Block& b, ListMarker marker) {
    b.kind = marker == ListMarker::None ? BlockKind::Paragraph : BlockKind::ListItem;
    b.style.quoteDepth = 0;
    b.style.listMarker = marker;
    if (marker == ListMarker::None) b.style.listDepth = 0;
}

bool containsProtectedTable(const Blocks&);

bool canFormatBlock(const Block& b) {
    return simple(b) && b.kind != BlockKind::Container;
}

// Compare only the fields edited by block formatting commands.
auto blockFormat(const Block& b) {
    const auto& s = b.style;
    return std::tie(b.kind, s.align, s.headingLevel, s.listMarker, s.listDepth, s.listIndex,
                    s.quoteDepth, s.margins.left);
}

} // namespace

struct RichTextEditor::Impl {
    RichTextEditor& owner;
    DocumentView view;
    EditState state;
    History history;
    std::optional<Selection> groupStart;
    std::optional<ui::A11yTextInfo> semantic;
    std::size_t semanticRevision{};
    std::vector<Location> locations;
    std::set<std::string> keys;
    std::size_t grouping{}, revision{};
    bool grouped{}, reveal{}, multiClick{}, checking{};
    std::string pressedLink;
    struct Composition {
        DocPos start, end, cursor, replacedEnd;
        bool hidden{};
        Blocks* parent{};
        std::size_t first{}, inserted{};
        std::optional<std::size_t> dirty;
        Blocks original;

        DocPos documentPosition(DocPos hit) const {
            if (hit <= start) return hit;
            if (hit < end) return start;
            if (hit.blockIndex == end.blockIndex)
                return {replacedEnd.blockIndex, replacedEnd.utf8Offset + (hit.utf8Offset - end.utf8Offset)};
            return {replacedEnd.blockIndex + (hit.blockIndex - end.blockIndex), hit.utf8Offset};
        }
    };
    std::optional<Composition> preview;
    bool isolateCommit{};
    PasteSanitizer sanitizer;
    SpellChecker* checker{};
    std::size_t spellGeneration{};
    std::vector<std::optional<SpellCache>> cache;

    explicit Impl(RichTextEditor& editor, gfx::DocumentImageCache* images)
        : owner(editor), view({}, images) {}

    DocPos first() const { return std::min(state.anchor, state.caret); }

    DocPos last() const { return std::max(state.anchor, state.caret); }

    const Block& block(std::size_t i) const { return locations[i].read(); }

    DocPos end(std::size_t i) const { return {i, block(i).text.size()}; }

    DocPos end() const { return end(locations.size() - 1); }

    DocPos clamp(DocPos p) const {
        if (p.blockIndex >= locations.size()) return end();
        const auto& b = block(p.blockIndex);
        auto& offset = p.utf8Offset;
        offset = std::min(offset, b.text.size());
        if (offset < b.text.size() && !asciiBreak(b.text, offset))
            offset = gfx::prevGraphemeCluster(b.text, offset + 1);
        if (auto span = spanAt(b, offset); span && span->isImage) offset = span->start;
        return p;
    }

    void refreshStyle() {
        auto p = first();
        if (state.anchor == state.caret && p.utf8Offset) --p.utf8Offset;
        while (p.blockIndex < last().blockIndex && p == end(p.blockIndex))
            p = {p.blockIndex + 1, 0};
        state.style = styleAt(block(p.blockIndex), p.utf8Offset);
    }

    void index() {
        Index index;
        index.entries.swap(locations);
        index.entries.clear();
        index.visit(state.doc.blocks);
        if (index.entries.empty()) {
            state.doc.blocks.emplace_back();
            auto last = state.doc.blocks.size() - 1;
            index.entries.push_back({&state.doc.blocks, last, {}, index.fills, 0, last});
        }
        locations = std::move(index.entries);
        std::size_t offset{};
        for (auto& loc : locations) {
            loc.plainOffset = offset;
            offset += loc.read().text.size() + 1; // One separator between adjacent text blocks.
        }
        state.anchor = clamp(state.anchor);
        state.caret = clamp(state.caret);
    }

    // A leaf replacement preserves every parent and table address. Only
    // offsets following the edited text need to change.
    bool updateIndex(const Delta& d) {
        if (d.removed.size() != 1 || state.doc.blocks.size() != d.outside + 1) return false;
        const auto& old = d.removed.front();
        const auto& next = state.doc.blocks[d.first];
        if (!simple(old) || !simple(next) || old.style.background != next.style.background) return false;
        auto it = std::upper_bound(locations.begin(), locations.end(), d.first,
                                   [](auto top, const Location& loc) { return top < loc.top; });
        if (it == locations.begin()) return false;
        if (it != locations.end()) {
            auto offset = std::prev(it)->plainOffset + next.text.size() + 1;
            auto previous = it->plainOffset;
            for (; it != locations.end(); ++it) it->plainOffset = it->plainOffset - previous + offset;
        }
        state.anchor = clamp(state.anchor);
        state.caret = clamp(state.caret);
        return true;
    }

    void reset(RichDocument doc, bool plain) {
        (void)doc.textBlocks();
        state = {};
        state.doc = std::move(doc);
        state.plain = plain;
        history = {};
        preview.reset();
        grouping = 0;
        groupStart.reset();
        grouped = false;
        cache.clear();
        index();
        refreshStyle();
        view.setDocument(state.doc);
        owner.value = view.value;
        refreshCaches();
        owner.onCancel();
        notify(true);
    }

    void repaint() const {
        auto ctx = owner.contextPtr();
        if (ctx && ctx->window) ctx->window->requestFrame();
    }

    void notify(bool edited) {
        auto id = ++revision;
        reveal = true;
        clearPreview();
        isolateCommit = false;
        if (auto* ctx = owner.contextPtr(); owner.states.focused && ctx && ctx->window)
            ctx->window->textInputChanged();
        repaint();
        if (grouping) return;
        WeakRef<RichTextEditor> alive(owner);
        if (edited) owner.documentChanged.emit();
        if (!alive.alive() || id != revision) return;
        owner.selectionChanged.emit();
        if (alive.alive() && id == revision) owner.formattingChanged.emit();
    }

    void refreshCaches() {
        keys.clear();
        cache.resize(locations.size());
        for (std::size_t i = 0; i < locations.size(); ++i) {
            if (cache[i] && cache[i]->text != block(i).text) cache[i].reset();
            for (const auto& span : block(i).spans)
                if (span.isImage && !span.imageKey.empty()) keys.insert(span.imageKey);
        }
    }

    static void collectTableTexts(const TableData& data, std::vector<std::string_view>& texts,
                                  std::vector<char>& seps, char sep) {
        const auto first = texts.size();
        for (const auto& row : data.rows) {
            char cellSep = '\n';
            for (const auto& cell : row.cells) {
                for (const auto& cb : cell.content()) {
                    collectBlockTexts(cb, texts, seps, cellSep);
                    cellSep = '\n';
                }
                cellSep = '\t';
            }
        }
        if (first < seps.size()) seps[first] = sep;
    }

    static void collectBlockTexts(const Block& b, std::vector<std::string_view>& texts,
                                  std::vector<char>& seps, char sep) {
        if (b.kind == BlockKind::Table) return collectTableTexts(b.table, texts, seps, sep);
        if (!b.text.empty() || b.children.empty()) {
            texts.push_back(b.text);
            seps.push_back(sep);
            sep = '\n';
        }
        for (const auto& child : b.children) {
            collectBlockTexts(child, texts, seps, sep);
            sep = '\n';
        }
    }

    static std::size_t plainSpanBytes(const std::vector<std::string_view>& texts) {
        std::size_t bytes = texts.empty() ? 0 : texts.size() - 1;
        for (auto text : texts) bytes += text.size();
        return bytes;
    }

    static std::string joinBlockTexts(const std::vector<std::string_view>& texts,
                                      const std::vector<char>& seps) {
        std::string out;
        out.reserve(plainSpanBytes(texts));
        for (std::size_t i = 0; i < texts.size(); ++i) {
            if (i) out += seps[i];
            out += texts[i];
        }
        return out;
    }

    static bool tableHasImages(const TableData& data) {
        for (const auto& row : data.rows)
            for (const auto& cell : row.cells)
                for (const auto& cb : cell.content())
                    if (blockHasImages(cb)) return true;
        return false;
    }

    static bool blockHasImages(const Block& b) {
        if (hasImages(b)) return true;
        if (b.kind == BlockKind::Table) return tableHasImages(b.table);
        return std::ranges::any_of(b.children, blockHasImages);
    }

    std::size_t firstLocation(std::size_t top) const {
        auto it = std::lower_bound(locations.begin(), locations.end(), top,
                                   [](const Location& l, auto n) { return l.top < n; });
        return std::size_t(it - locations.begin());
    }

    bool canSyncRange(std::size_t lo, std::size_t count, std::size_t top, std::size_t oldBytes) const {
        if (lo + count > locations.size() || locations[lo].top != top) return false;
        const auto off = locations[lo].plainOffset;
        return off <= owner.value.size() && oldBytes <= owner.value.size() - off;
    }

    void invalidateChangedSpell(std::size_t lo, const std::vector<std::string_view>& oldTexts,
                                const std::vector<std::string_view>& nextTexts) {
        cache.resize(locations.size());
        for (std::size_t j = 0; j < nextTexts.size(); ++j)
            if (oldTexts[j] != nextTexts[j]) cache[lo + j].reset();
    }

    bool syncComplexBlock(std::size_t top) {
        auto& old = view.document_.blocks[top];
        const auto& next = state.doc.blocks[top];
        if (old.style.floatMode != FloatMode::None || next.style.floatMode != FloatMode::None) return false;
        std::vector<std::string_view> oldTexts, nextTexts;
        std::vector<char> oldSeps, nextSeps;
        collectBlockTexts(old, oldTexts, oldSeps, '\n');
        collectBlockTexts(next, nextTexts, nextSeps, '\n');
        if (oldTexts.empty() || oldTexts.size() != nextTexts.size()) return false;
        const auto lo = firstLocation(top);
        const auto oldBytes = plainSpanBytes(oldTexts);
        if (!canSyncRange(lo, nextTexts.size(), top, oldBytes)) return false;
        owner.value.replace(locations[lo].plainOffset, oldBytes, joinBlockTexts(nextTexts, nextSeps));
        invalidateChangedSpell(lo, oldTexts, nextTexts);
        if (blockHasImages(old) || blockHasImages(next)) refreshCaches();
        old = next;
        view.invalidateEdit(top);
        return true;
    }

    bool syncBlock(std::size_t top) {
        if (top >= view.document_.blocks.size() || view.document_.blocks.size() != state.doc.blocks.size())
            return false;
        auto& old = view.document_.blocks[top];
        const auto& next = state.doc.blocks[top];
        if (!simple(old) || !simple(next)) return syncComplexBlock(top);
        const auto lo = firstLocation(top);
        if (!canSyncRange(lo, 1, top, old.text.size())) return false;
        owner.value.replace(locations[lo].plainOffset, old.text.size(), next.text);
        if (old.text != next.text) cache[lo].reset();
        if (hasImages(old) || hasImages(next)) refreshCaches();
        old = next;
        view.invalidateEdit(top);
        return true;
    }

    static bool hasImages(const Block& b) {
        return std::ranges::any_of(b.spans, [](const auto& span) { return span.isImage; });
    }

    void sync(std::optional<std::size_t> dirty) {
        clearPreview();
        owner.onCancel();
        if (!dirty || !syncBlock(*dirty)) {
            refreshCaches();
            view.updateDocumentWithoutRepaint(state.doc);
            owner.value = view.value;
        }
        notify(true);
    }

    Pending capture(std::size_t a, std::size_t b) const {
        auto top = locations[a].top;
        return {state, Delta(state.doc.blocks, top, locations[b].top - top + 1)};
    }

    Pending capture() const { return capture(first().blockIndex, last().blockIndex); }

    Pending captureAll() const { return {state, Delta(state.doc.blocks, 0, state.doc.blocks.size())}; }

    void rollback(Pending before) {
        static_cast<Selection&>(state) = std::move(before.selection);
        auto& d = before.change;
        replaceBlocks(state.doc.blocks, d.first, state.doc.blocks.size() - d.outside, std::move(d.removed));
        index();
    }

    Clock::Time now() const {
        auto* ctx = owner.contextPtr();
        if (ctx && ctx->loop) return ctx->loop->now();
        return std::chrono::duration_cast<Clock::Time>(std::chrono::steady_clock::now().time_since_epoch());
    }

    void commit(Pending before, EditRun kind = EditRun::None) {
        auto& d = before.change;
        if (!updateIndex(d)) index();
        d.finish(state.doc.blocks);
        std::optional<std::size_t> dirty;
        if (d.single()) dirty = d.first;
        history.record(std::move(before), state, grouping ? EditRun::None : kind, now(), grouped, groupStart);
        grouped = grouping != 0;
        sync(dirty);
    }

    bool restore(bool redo) {
        auto& src = redo ? history.future : history.past;
        auto& dst = redo ? history.past : history.future;
        if (src.empty() || grouping) return false;
        auto& tx = src.back();
        if (redo) {
            for (const auto& change : tx.changes) change.apply(state.doc.blocks, true);
        } else {
            for (auto i = tx.changes.rbegin(); i != tx.changes.rend(); ++i) i->apply(state.doc.blocks, false);
        }
        static_cast<Selection&>(state) = redo ? tx.after : tx.before;
        const auto dirty = tx.dirty();
        dst.push_back(std::move(tx));
        src.pop_back();
        history.run = EditRun::None;
        index();
        sync(dirty);
        return true;
    }

    bool locked() const {
        for (auto i = first().blockIndex; i <= last().blockIndex; ++i)
            if (locations[i].cell.locked) return true;
        return false;
    }

    bool consecutiveLeaf(std::size_t a, std::size_t i) const {
        const auto& start = locations[a];
        const auto& entry = locations[i];
        return entry.parent == start.parent && entry.index == start.index + (i - a) &&
               block(i).children.empty();
    }

    bool replaceable(std::size_t a, std::size_t b) const {
        // A table can contribute zero or many positions to the flattened index.
        for (auto i = a; i <= b; ++i)
            if (locations[i].cell.locked || !consecutiveLeaf(a, i)) return false;
        return true;
    }

    bool replaceable() const { return replaceable(first().blockIndex, last().blockIndex); }

    bool canReplaceSelection() const {
        if (!owner.hasSelection()) return false;
        if (first() == DocPos{} && last() == end() && !containsProtectedTable(state.doc.blocks))
            return true;
        return replaceable();
    }

    // Splice a sequence of blocks. Only the two open paragraph ends merge.
    // Whole tables, rules and wrappers keep their own structural boundaries.
    DocPos prepareParts(Blocks& parts, bool inherit, DocPos a, DocPos b) const {
        const auto& left = block(a.blockIndex);
        const auto& right = block(b.blockIndex);
        Block prefix = slice(left, 0, a.utf8Offset);
        Block suffix = slice(right, b.utf8Offset, right.text.size());
        if (!simple(prefix)) prefix = {};
        if (!simple(suffix)) suffix = {};
        if (inherit) {
            for (auto& part : parts) {
                part.style = prefix.style;
                part.kind = prefix.kind;
            }
        }
        if (simple(parts.front())) {
            if (!prefix.text.empty() || inherit) {
                parts.front().kind = prefix.kind;
                parts.front().style = prefix.style;
            }
            Block head = std::move(parts.front());
            parts.front() = {};
            parts.front().kind = head.kind;
            parts.front().style = head.style;
            appendSlice(parts.front(), prefix, 0, prefix.text.size());
            appendSlice(parts.front(), head, 0, head.text.size());
        } else if (!prefix.text.empty())
            parts.insert(parts.begin(), std::move(prefix));
        if (!simple(parts.back())) parts.push_back({});
        Index inserted;
        inserted.visit(parts);
        DocPos target{a.blockIndex + inserted.entries.size() - 1, parts.back().text.size()};
        appendSlice(parts.back(), suffix, 0, suffix.text.size());
        return target;
    }

    DocPos splice(Blocks parts, bool inherit) {
        auto target = prepareParts(parts, inherit, first(), last());
        auto start = locations[first().blockIndex], finish = locations[last().blockIndex];
        auto& siblings = *start.parent;
        auto count = siblings.empty() ? 0 : finish.index + 1 - start.index;
        replaceBlocks(siblings, start.index, count, std::move(parts));
        return target;
    }

    // Whole-document replacement also covers selections spanning editable cells.
    struct Replacement {
        bool inherit = true;
        EditRun run{};
        bool enterTable = false;
        std::optional<DocPos> deletion{};
        std::optional<std::pair<DocPos, DocPos>> inputRange{};
    };

    std::optional<Pending> prepareReplacement(const Replacement& options) {
        Selection original = state;
        if (options.inputRange) {
            state.anchor = options.inputRange->first;
            state.caret = options.inputRange->second;
        }
        if (options.deletion) state.anchor = *options.deletion;
        bool local = replaceable();
        if (!local && (options.deletion || !canReplaceSelection())) {
            static_cast<Selection&>(state) = std::move(original);
            return {};
        }
        auto pending = local ? capture() : captureAll();
        pending.selection = std::move(original);
        if (!local) {
            state.doc.blocks = {Block{}};
            index();
        }
        return pending;
    }

    bool replace(Blocks parts, Replacement options) {
        if (parts.empty()) return false;
        auto before = prepareReplacement(options);
        if (!before) return false;
        const bool leaf = parts.size() == 1 && simple(parts.front());
        auto target = first();
        if (target.utf8Offset) ++target.blockIndex;
        target.utf8Offset = 0;
        auto after = splice(std::move(parts), options.inherit);
        state.anchor = state.caret = options.enterTable ? target : after;
        try {
            if (!leaf) (void)state.doc.textBlocks();
        } catch (const std::invalid_argument&) {
            rollback(std::move(*before));
            return false;
        }
        commit(std::move(*before), options.run);
        return true;
    }

    bool replace(Blocks parts) { return replace(std::move(parts), {}); }

    bool insert(std::string text, bool run) {
        if (text.empty()) return false;
        auto kind = run && !owner.hasSelection() ? EditRun::Typing : EditRun::None;
        return replace({styled(std::move(text), state.style)}, {.run = kind});
    }

    DocPos step(bool forward, bool byWord) const {
        auto pos = state.caret;
        if (forward && pos == end(pos.blockIndex)) return pos == end() ? pos : DocPos{pos.blockIndex + 1, 0};
        if (!forward && !pos.utf8Offset) return pos.blockIndex ? end(pos.blockIndex - 1) : pos;
        pos.utf8Offset = jump(block(pos.blockIndex), pos.utf8Offset, forward, byWord);
        return pos;
    }

    bool erase(bool forward, bool byWord) {
        if (owner.hasSelection()) return replace({Block{}});
        auto next = step(forward, byWord);
        if (next == state.caret) return false;
        const auto kind = forward ? EditRun::Delete : EditRun::Backspace;
        return replace({Block{}}, {.run = kind, .deletion = next});
    }

    void enter(bool soft) {
        if (soft) {
            insert("\n", false);
            return;
        }
        const auto& b = block(first().blockIndex);
        if (b.kind == BlockKind::ListItem && b.text.empty() && !owner.hasSelection()) {
            owner.toggleList(ListMarker::None);
            return;
        }
        Blocks parts(2);
        if (b.kind == BlockKind::Hr) {
            if (!owner.hasSelection()) parts.front() = b;
            replace(std::move(parts), {.inherit = false});
            return;
        }
        parts[0].kind = parts[1].kind = b.kind;
        parts[0].style = parts[1].style = b.style;
        if (b.kind == BlockKind::ListItem && b.style.listIndex < std::numeric_limits<int>::max())
            ++parts[1].style.listIndex;
        replace(std::move(parts), {.inherit = false});
    }

    void formatRange(std::size_t i, const Change& change, bool clear) {
        auto& b = locations[i].write();
        auto from = i == first().blockIndex ? first().utf8Offset : 0;
        auto to = i == last().blockIndex ? last().utf8Offset : b.text.size();
        auto part = slice(b, 0, from);
        appendSlice(part, b, from, to, change);
        appendSlice(part, b, to, b.text.size());
        b.spans = std::move(part.spans);
        if (clear && !from && to == b.text.size() && simple(b)) {
            b.kind = BlockKind::Paragraph;
            b.style = {};
        }
    }

    void format(const Change& change, bool clear = false) {
        if (state.plain || locked()) return;
        history.run = EditRun::None;
        if (!owner.hasSelection()) {
            change(state.style);
            if (!grouping) owner.formattingChanged.emit();
            return;
        }
        auto before = capture();
        for (auto i = first().blockIndex; i <= last().blockIndex; ++i) formatRange(i, change, clear);
        change(state.style);
        commit(std::move(before));
    }

    void blocks(const std::function<void(Block&)>& op) {
        if (state.plain || locked()) return;
        std::optional<Pending> before;
        auto stop = last().blockIndex;
        if (!last().utf8Offset && stop > first().blockIndex) --stop;
        for (auto i = first().blockIndex; i <= stop; ++i) {
            const auto& original = block(i);
            if (!canFormatBlock(original)) continue;
            Block updated;
            updated.kind = original.kind;
            updated.style = original.style;
            op(updated);
            if (blockFormat(original) == blockFormat(updated)) continue;
            if (!before) before = capture();
            auto& b = locations[i].write();
            b.kind = updated.kind;
            b.style = updated.style;
        }
        if (before) commit(std::move(*before));
    }

    bool tab(std::uint8_t mods);

    void selectCell(Cell cell) {
        for (std::size_t i = 0; i < locations.size(); ++i) {
            auto target = locations[i].cell;
            if (target.table == cell.table && target.row == cell.row && target.col == cell.col) {
                state.anchor = state.caret = {i, 0};
                break;
            }
        }
        refreshStyle();
    }

    bool resizeTable(bool rows, bool insert, bool after);
    bool paste(RichDocument doc, bool plain);
    static void filterErrors(std::vector<SpellRange>&, const std::vector<std::size_t>&);
    std::vector<SpellRange> errors(std::size_t i);
    std::vector<std::size_t> visibleBlocks() const;
    bool paintErrors(gfx::Painter&, ui::UiContext&);
    void paintRanges(gfx::Painter&, ui::UiContext&, std::size_t, std::span<const SpellRange>) const;
    std::size_t flat(DocPos p) const { return locations[p.blockIndex].plainOffset + p.utf8Offset; }
    std::optional<DocPos> position(std::size_t offset) const;
    using InputRange = std::pair<DocPos, DocPos>;
    std::optional<InputRange> inputRange(std::optional<window::TextInputRange> range) const;
    void eraseInterval(DocPos start, DocPos finish);
    bool trimSelection(InputRange);
    bool commitInput(const window::TextInputEdit&, InputRange);
    void showDocument(std::optional<std::size_t> dirty);
    void overlay(Composition&, Blocks);
    void clearPreview();
    DocPos pointerPosition(gfx::PointF point, bool pressed) {
        const auto hit = view.layout().hitTest(point);
        if (!preview || !pressed) return hit;
        const auto pos = preview->documentPosition(hit);
        ++revision;
        isolateCommit = false;
        clearPreview();
        return pos;
    }
    bool showPreview(const window::ImePreeditEvent&, InputRange, bool hidden);
    void paintPreview(gfx::Painter&, ui::UiContext&);
    void paintCaret(gfx::Painter&, ui::UiContext&);
    void underline(gfx::Painter&, ui::UiContext&, gfx::RectF) const;
    void prepare(ui::UiContext&);
    float scrollGrab{-1};
    ui::detail::VerticalBar scrollBar() const {
        return {ui::inset(owner.bounds, 1, 1), view.layout().height() - view.bounds.height,
                view.scrollOffset().y};
    }
    void dragScroll(float y) {
        view.offset_ = view.boundedOffset({view.offset_.x, scrollBar().offsetAt(y, scrollGrab)});
    }
    bool scrollPointer(const window::PointerButtonEvent& e, ui::UiContext& ctx) {
        if (!ctx.compactMetrics()) return false;
        if (!scrollBar().pointer(e, scrollGrab)) return false;
        owner.states.pressed = e.pressed;
        if (e.pressed) dragScroll(e.y);
        return true;
    }
    gfx::RectF cursor(const LineBox** active = nullptr) const;
    gfx::RectF structuralCursor() const;
    bool sameColumn(const LineBox& line) const {
        const auto here = locations[state.caret.blockIndex].cell;
        if (!here.table || here.locked) return true;
        const auto cell = locations[view.layout().runs()[line.firstRun].start.blockIndex].cell;
        return cell.table != here.table || cell.col == here.col;
    }
    static float lineGap(gfx::RectF box, float edge, bool forward) {
        return forward ? box.y - edge : edge - box.bottom();
    }

    static float remainingGap(const detail::VerticalIndex& index, std::size_t j, float edge, bool forward) {
        return forward ? index.minTop[j] - edge : edge - index.maxBottom[j];
    }

    const LineBox* adjacentLine(gfx::RectF band, float x, bool forward) const;
    gfx::RectF screen(gfx::RectF r) const;
    gfx::PointF local(float x, float y) const;
    DocPos lineMove(Key key, bool forward, ui::UiContext& ctx);

    static bool movesForward(Key key) { return key == Key::Right || key == Key::End || key == Key::Down; }

    void navigate(Key, bool control, bool extend, ui::UiContext&);
    void selectWord(DocPos);

    void click(DocPos pos, const window::PointerButtonEvent& e) {
        if (multiClick || (e.mods & window::ModShift)) pressedLink.clear();
        if (e.clickCount >= 3)
            owner.setSelection({pos.blockIndex, 0}, end(pos.blockIndex));
        else if (multiClick)
            selectWord(pos);
        else
            owner.setCaret(pos, e.mods & window::ModShift);
    }

    bool shortcut(Key, ui::UiContext&);
    bool editKey(const window::KeyEvent&, ui::UiContext&, bool control, bool shift);
};

RichTextEditor::RichTextEditor(RichDocument doc, gfx::DocumentImageCache* images)
    : Widget(ui::SemanticRole::TextArea), impl_(std::make_unique<Impl>(*this, images)) {
    states.focusable = true;
    preferred = {480, 320};
    setDocument(std::move(doc));
}

RichTextEditor::~RichTextEditor() { detachLifetime(); }

void RichTextEditor::setDocument(RichDocument doc) { impl_->reset(std::move(doc), false); }

void RichTextEditor::setPlainText(std::string_view text) {
    impl_->reset(paragraphs(clean(text)), plainTextMode());
}

const RichDocument& RichTextEditor::document() const { return impl_->state.doc; }

std::string RichTextEditor::plainText() const { return document().plainText(); }

bool RichTextEditor::plainTextMode() const { return impl_->state.plain; }

DocPos RichTextEditor::caret() const { return impl_->state.caret; }

DocPos RichTextEditor::anchor() const { return impl_->state.anchor; }

bool RichTextEditor::hasSelection() const { return caret() != anchor(); }

const InlineStyle& RichTextEditor::typingStyle() const { return impl_->state.style; }

const std::set<std::string>& RichTextEditor::referencedImageKeys() const { return impl_->keys; }

void RichTextEditor::setImageCache(gfx::DocumentImageCache* cache) {
    impl_->view.setImageCache(cache);
    impl_->repaint();
}

void RichTextEditor::setSelection(DocPos a, DocPos b) {
    auto& d = *impl_;
    d.history.run = EditRun::None;
    d.state.anchor = d.clamp(a);
    d.state.caret = d.clamp(b);
    d.refreshStyle();
    d.notify(false);
}

void RichTextEditor::setCaret(DocPos p, bool extend) { setSelection(extend ? anchor() : p, p); }

void RichTextEditor::selectAll() { setSelection({}, impl_->end()); }

std::string RichTextEditor::selectedPlainText() const {
    auto a = impl_->first(), b = impl_->last();
    const auto start = impl_->flat(a);
    return value.substr(start, impl_->flat(b) - start);
}

void RichTextEditor::beginTransaction() {
    impl_->history.run = EditRun::None;
    if (!impl_->grouping) impl_->groupStart = impl_->state;
    ++impl_->grouping;
}

void RichTextEditor::endTransaction() {
    auto& d = *impl_;
    if (!d.grouping || --d.grouping) return;
    d.groupStart.reset();
    if (d.grouped) d.history.closeGroup(d.state);
    d.notify(std::exchange(d.grouped, false));
}

bool RichTextEditor::canUndo() const { return !impl_->grouping && !impl_->history.past.empty(); }

bool RichTextEditor::canRedo() const { return !impl_->grouping && !impl_->history.future.empty(); }

std::size_t RichTextEditor::historyBytes() const noexcept { return impl_->history.bytes; }

bool RichTextEditor::undo() { return impl_->restore(false); }

bool RichTextEditor::redo() { return impl_->restore(true); }

void RichTextEditor::setPlainTextMode(bool plain) {
    auto& d = *impl_;
    if (plain == plainTextMode()) return;
    auto before = d.captureAll();
    if (plain) {
        auto doc = paragraphs(plainText());
        doc.generation = document().generation;
        d.state.doc = std::move(doc);
    }
    d.state.plain = plain;
    d.state.style = {};
    d.commit(std::move(before));
}

void RichTextEditor::toggleBold() {
    bool enable = !typingStyle().bold;
    impl_->format([=](InlineStyle& s) { s.bold = enable; });
}

void RichTextEditor::toggleItalic() {
    bool enable = !typingStyle().italic;
    impl_->format([=](InlineStyle& s) { s.italic = enable; });
}

void RichTextEditor::toggleUnderline() {
    bool enable = !typingStyle().underline;
    impl_->format([=](InlineStyle& s) { s.underline = enable; });
}

void RichTextEditor::toggleStrike() {
    bool enable = !typingStyle().strike;
    impl_->format([=](InlineStyle& s) { s.strike = enable; });
}

void RichTextEditor::setTextColor(std::optional<Color> color) {
    impl_->format([=](InlineStyle& s) { s.foreground = color; });
}

void RichTextEditor::setBackgroundColor(std::optional<Color> color) {
    impl_->format([=](InlineStyle& s) { s.background = color; });
}

void RichTextEditor::setFontSize(float size) {
    impl_->format([=](InlineStyle& s) { s.fontSizePx = dimension(size); });
}

void RichTextEditor::setFontFamily(std::string family) {
    family = clean(family);
    impl_->format([&](InlineStyle& s) { s.fontFamily = family; });
}

void RichTextEditor::clearFormatting() {
    impl_->format([](InlineStyle& s) { s = {}; }, true);
}

void RichTextEditor::setAlignment(TextAlign align) {
    impl_->blocks([=](Block& b) { b.style.align = align; });
}

void RichTextEditor::setHeadingLevel(int level) {
    impl_->blocks([=](Block& b) {
        listStyle(b, ListMarker::None);
        b.style.headingLevel = std::clamp(level, 0, 6);
        if (b.style.headingLevel) b.kind = BlockKind::Heading;
    });
}

void RichTextEditor::toggleList(ListMarker marker) {
    if (impl_->block(impl_->first().blockIndex).style.listMarker == marker) marker = ListMarker::None;
    int number = 1;
    impl_->blocks([&](Block& b) {
        if (marker == ListMarker::None && b.kind != BlockKind::ListItem) return;
        listStyle(b, marker);
        b.style.listIndex = number++;
    });
}

void RichTextEditor::indent() {
    impl_->blocks([](Block& b) {
        if (b.kind == BlockKind::ListItem)
            b.style.listDepth = std::clamp(b.style.listDepth, 0, 31) + 1;
        else
            b.style.margins.left = dimension(b.style.margins.left + 21);
    });
}

void RichTextEditor::outdent() {
    impl_->blocks([](Block& b) {
        if (b.kind == BlockKind::ListItem)
            b.style.listDepth = std::clamp(b.style.listDepth, 1, 32) - 1;
        else
            b.style.margins.left = dimension(b.style.margins.left - 21);
    });
}

void RichTextEditor::toggleBlockquote() {
    impl_->blocks([](Block& b) {
        bool enable = b.kind != BlockKind::Blockquote;
        listStyle(b, ListMarker::None);
        if (enable) b.kind = BlockKind::Blockquote;
        b.style.quoteDepth = enable ? 1 : 0;
    });
}

void RichTextEditor::insertHorizontalRule() {
    if (plainTextMode()) return;
    Block rule;
    rule.kind = BlockKind::Hr;
    impl_->replace({rule}, {.inherit = false});
}

void RichTextEditor::insertLink(std::string href, std::optional<std::string> label) {
    if (plainTextMode()) return;
    href = clean(href);
    if (!label && hasSelection()) {
        impl_->format([&](InlineStyle& s) { s.href = href; });
        return;
    }
    auto style = typingStyle();
    style.href = href;
    auto text = label ? clean(*label) : href;
    if (!text.empty()) impl_->replace({styled(std::move(text), std::move(style))});
}

namespace {
void unlink(Block& b, std::size_t i) {
    auto href = b.spans[i].style.href;
    while (i && b.spans[i - 1].style.href == href &&
           b.spans[i - 1].start + b.spans[i - 1].length == b.spans[i].start)
        --i;
    auto next = b.spans[i].start;
    for (; i < b.spans.size(); ++i) {
        auto& s = b.spans[i];
        if (s.start != next || s.style.href != href) break;
        s.style.href.clear();
        next += s.length;
    }
    auto spans = std::exchange(b.spans, {});
    for (auto& span : spans) appendSpan(b, std::move(span));
}
} // namespace

void RichTextEditor::removeLink() {
    auto& d = *impl_;
    if (plainTextMode() || d.locked()) return;
    auto pos = caret();
    const auto& current = d.block(pos.blockIndex);
    auto span = spanAt(current, pos.utf8Offset);
    if ((!span || span->style.href.empty()) && pos.utf8Offset)
        span = spanAt(current, pos.utf8Offset - 1);
    if (hasSelection() || !span || span->style.href.empty()) {
        d.format([](InlineStyle& s) { s.href.clear(); });
        return;
    }
    auto before = d.capture();
    auto& b = d.locations[pos.blockIndex].write();
    unlink(b, std::size_t(span - b.spans.data()));
    d.state.style.href.clear();
    d.commit(std::move(before));
}

void RichTextEditor::insertImage(std::string key, std::string alt, float w, float h) {
    key = clean(key);
    if (key.empty() || plainTextMode()) return;
    Block image;
    image.text = "\xef\xbf\xbc";
    image.spans.push_back(
        {0, image.text.size(), typingStyle(), true, std::move(key), clean(alt), dimension(w), dimension(h)});
    impl_->replace({image});
}

bool RichTextEditor::insertTable(std::size_t rows, std::size_t cols) {
    if (plainTextMode() || !rows || !cols || rows > maxRows || cols > maxCols) return false;
    Block table;
    table.kind = BlockKind::Table;
    table.table.fixedLayout = true;
    table.table.borderCollapse = true;
    table.table.rows.resize(rows);
    for (auto& row : table.table.rows) row.cells.resize(cols, emptyCell());
    return impl_->replace({std::move(table)}, {.inherit = false, .enterTable = true});
}

bool RichTextEditor::isProtectedTableAt(DocPos p) const {
    return p.blockIndex < impl_->locations.size() && impl_->locations[p.blockIndex].cell.locked;
}

bool RichTextEditor::Impl::tab(std::uint8_t mods) {
    if (mods != window::ModNone && mods != window::ModShift) return false;
    bool backwards = mods == window::ModShift;
    auto i = state.caret.blockIndex;
    auto here = locations[i].cell;
    if (!here.table) return false;
    while (backwards ? i > 0 : i + 1 < locations.size()) {
        i = backwards ? i - 1 : i + 1;
        auto cell = locations[i].cell;
        if (cell.table == here.table && cell.row == here.row && cell.col == here.col) continue;
        owner.setCaret({i, 0});
        return true;
    }
    return false;
}

namespace {
bool containsProtectedTable(const Blocks& blocks) {
    for (const auto& b : blocks) {
        if (protectedTable(b.table) || containsProtectedTable(b.children)) return true;
        for (const auto& row : b.table.rows)
            for (const auto& cell : row.cells)
                if (containsProtectedTable(cell.blocks)) return true;
    }
    return false;
}

bool resizeRows(Cell& c, bool insert, bool after) {
    auto& rows = c.table->rows;
    if (insert) {
        if (rows.size() >= maxRows) return false;
        TableRow row;
        row.cells.resize(rows[c.row].cells.size(), emptyCell());
        c.row += after;
        rows.insert(rows.begin() + c.row, std::move(row));
    } else {
        if (rows.size() == 1) return false;
        for (const auto& cell : rows[c.row].cells)
            if (containsProtectedTable(cell.blocks)) return false;
        rows.erase(rows.begin() + c.row);
        c.row = std::min(c.row, rows.size() - 1);
    }
    return true;
}

bool resizeColumns(Cell& c, bool insert, bool after) {
    auto& rows = c.table->rows;
    auto size = rows[c.row].cells.size();
    if (insert ? size >= maxCols : size == 1) return false;
    for (const auto& row : rows) {
        if (row.cells.size() != size) return false;
        if (!insert && containsProtectedTable(row.cells[c.col].blocks)) return false;
    }
    if (insert) c.col += after;
    for (auto& row : rows) {
        auto it = row.cells.begin() + c.col;
        if (insert)
            row.cells.insert(it, emptyCell());
        else
            row.cells.erase(it);
    }
    c.col = std::min(c.col, rows.front().cells.size() - 1);
    return true;
}
} // namespace

bool RichTextEditor::Impl::resizeTable(bool rows, bool insert, bool after) {
    auto cell = locations[state.caret.blockIndex].cell;
    if (!cell.table || cell.locked || locked()) return false;
    auto before = capture();
    bool ok = rows ? resizeRows(cell, insert, after) : resizeColumns(cell, insert, after);
    if (!ok) return false;
    try {
        (void)state.doc.textBlocks();
    } catch (const std::invalid_argument&) {
        rollback(std::move(before));
        return false;
    }
    index();
    selectCell(cell);
    commit(std::move(before));
    return true;
}

bool RichTextEditor::insertTableRow(bool after) { return impl_->resizeTable(true, true, after); }

bool RichTextEditor::deleteTableRow() { return impl_->resizeTable(true, false, false); }

bool RichTextEditor::insertTableColumn(bool after) { return impl_->resizeTable(false, true, after); }

bool RichTextEditor::deleteTableColumn() { return impl_->resizeTable(false, false, false); }

namespace {
// The clipboard representation is a sequence of selected text blocks, with
// UTF-8 byte ranges. Table cells contribute their text in document order.
constexpr std::string_view fragmentMime = "application/x-nuski-richtext+json";
using Json = core::JsonValue;
using Array = Json::Array;
using Integer = std::int64_t;

Json packColor(std::optional<Color> color) { return color ? Json(Integer(color->rgba8())) : Json{}; }

Json packSpan(const InlineSpan& s) {
    const auto& f = s.style;
    return Array{Integer(s.start),
                 Integer(s.length),
                 f.bold,
                 f.italic,
                 f.underline,
                 f.strike,
                 f.monospace,
                 f.fontSizePx,
                 packColor(f.foreground),
                 packColor(f.background),
                 f.href,
                 f.fontFamily,
                 int(f.verticalAlign),
                 s.isImage,
                 s.imageKey,
                 s.altText,
                 s.imgWidth,
                 s.imgHeight};
}

Json packBlock(const Block& b) {
    Array spans;
    for (const auto& s : b.spans) spans.push_back(packSpan(s));
    return Array{b.text,
                 int(b.kind),
                 int(b.style.align),
                 int(b.style.listMarker),
                 b.style.listIndex,
                 b.style.listDepth,
                 b.style.headingLevel,
                 b.style.quoteDepth,
                 std::move(spans),
                 b.style.margins.left};
}

template <class T> const T& field(const Json& j) {
    if (auto p = j.getIf<T>()) return *p;
    throw std::invalid_argument("Clipboard type");
}

int number(const Json& j, int max) {
    auto n = field<Integer>(j);
    if (n < 0 || n > max) throw std::invalid_argument("Clipboard value");
    return int(n);
}

float pixels(const Json& j) {
    if (auto n = j.getIf<double>()) return float(std::clamp(*n, 0., 4096.));
    return float(number(j, 4096));
}

std::optional<Color> color(const Json& j) {
    if (j.type() == Json::Type::Null) return {};
    return Color::fromRgba8(std::uint32_t(field<Integer>(j)));
}

InlineSpan unpackSpan(const Array& a) {
    if (a.size() != 18) throw std::invalid_argument("Clipboard span");
    InlineStyle f{field<bool>(a[2]),
                  field<bool>(a[3]),
                  field<bool>(a[4]),
                  field<bool>(a[5]),
                  field<bool>(a[6]),
                  pixels(a[7]),
                  color(a[8]),
                  color(a[9]),
                  field<std::string>(a[10]),
                  field<std::string>(a[11]),
                  VerticalAlign(number(a[12], 2))};
    return {std::size_t(number(a[0], maxPaste)),
            std::size_t(number(a[1], maxPaste)),
            std::move(f),
            field<bool>(a[13]),
            field<std::string>(a[14]),
            field<std::string>(a[15]),
            pixels(a[16]),
            pixels(a[17])};
}

Block unpackBlock(const Array& a) {
    if (a.size() != 9 && a.size() != 10) throw std::invalid_argument("Clipboard block");
    Block b;
    b.text = field<std::string>(a[0]);
    b.kind = BlockKind(number(a[1], int(BlockKind::Container)));
    if (b.kind == BlockKind::Table) throw std::invalid_argument("Expected text block");
    b.style.align = TextAlign(number(a[2], 3));
    b.style.listMarker = ListMarker(number(a[3], 4));
    b.style.listIndex = number(a[4], std::numeric_limits<int>::max());
    b.style.listDepth = number(a[5], 32);
    b.style.headingLevel = number(a[6], 6);
    b.style.quoteDepth = number(a[7], 32);
    if (a.size() == 10) b.style.margins.left = pixels(a[9]);
    for (auto& span : field<Array>(a[8])) b.spans.push_back(unpackSpan(field<Array>(span)));
    return b;
}

RichDocument unpack(const std::vector<std::uint8_t>& bytes) {
    RichDocument doc;
    if (bytes.empty() || bytes.size() > maxPaste * 4) return {};
    auto json = Json::parse(std::string(bytes.begin(), bytes.end()), core::JsonParseOptions{true, 6});
    if (!json) return {};
    try {
        for (auto& item : field<Array>(*json)) {
            if (doc.blocks.size() >= maxParts) return {};
            doc.blocks.push_back(unpackBlock(field<Array>(item)));
        }
    } catch (const std::invalid_argument&) {
        return {};
    }
    return doc;
}
} // namespace

void RichTextEditor::setPasteSanitizer(PasteSanitizer fn) { impl_->sanitizer = std::move(fn); }

namespace {
bool sanitizePaste(RichDocument& doc, bool plain, const InlineStyle& style) {
    try {
        PasteBudget{}.sanitize(doc.blocks);
        auto entries = doc.textBlocks();
        if (entries.empty()) return false;
        if (entries.size() == 1 && entries.front().block->text.empty() && simple(doc.blocks.front()))
            return false;
        if (plain) {
            auto text = doc.plainText();
            if (text.empty() || std::count(text.begin(), text.end(), '\n') >= int(maxParts)) return false;
            doc = paragraphs(text, style);
        }
    } catch (const std::invalid_argument&) {
        return false;
    }
    return true;
}
} // namespace

bool RichTextEditor::Impl::paste(RichDocument doc, bool plain) {
    auto fn = sanitizer;
    auto id = revision;
    WeakRef<RichTextEditor> alive(owner);
    if (fn) fn(doc);
    if (!alive.alive() || id != revision || doc.blocks.empty()) return false;
    if (!sanitizePaste(doc, plain || state.plain, state.style)) return false;
    return replace(std::move(doc.blocks), {.inherit = plain || state.plain});
}

bool RichTextEditor::pastePlain(std::string_view text) {
    if (text.empty() || text.size() > maxPaste) return false;
    return impl_->paste({{styled(std::string(text), {})}}, true);
}

bool RichTextEditor::pasteRich(RichDocument doc) { return impl_->paste(std::move(doc), false); }

void RichTextEditor::copy(ui::UiContext& ctx) const {
    if (!hasSelection()) return;
    auto plain = selectedPlainText();
    if (ctx.window && !plainTextMode() && plain.size() <= maxPaste) {
        Array items;
        auto a = impl_->first(), b = impl_->last();
        for (auto i = a.blockIndex; i <= b.blockIndex; ++i) {
            auto& part = impl_->block(i);
            items.push_back(packBlock(slice(part, i == a.blockIndex ? a.utf8Offset : 0,
                                            i == b.blockIndex ? b.utf8Offset : part.text.size())));
        }
        try {
            auto rich = Json(std::move(items)).serialize();
            window::ClipboardMimeData data;
            data.entries.push_back({"text/plain", {plain.begin(), plain.end()}});
            data.entries.push_back({std::string(fragmentMime), {rich.begin(), rich.end()}});
            if (ctx.window->setClipboardData(std::move(data))) return;
        } catch (const std::invalid_argument&) {
            // Plain UTF-8 remains available for unsupported rich metadata.
        }
    }
    ctx.copy(std::move(plain));
}

void RichTextEditor::cut(ui::UiContext& ctx) {
    if (!impl_->canReplaceSelection()) return;
    WeakRef<RichTextEditor> alive(*this);
    auto id = impl_->revision;
    copy(ctx);
    if (alive.alive() && id == impl_->revision) impl_->replace({Block{}});
}

void RichTextEditor::paste(ui::UiContext& ctx) {
    if (ctx.window && !plainTextMode()) {
        auto data = ctx.window->clipboardData({&fragmentMime, 1});
        if (!data.entries.empty() && data.entries.front().mimeType == fragmentMime) {
            auto doc = unpack(data.entries.front().bytes);
            if (!doc.blocks.empty()) {
                pasteRich(std::move(doc));
                return;
            }
        }
    }
    pastePlain(ctx.paste());
}

void RichTextEditor::setSpellChecker(SpellChecker* checker) {
    impl_->checker = checker;
    recheckSpell();
}

void RichTextEditor::recheckSpell() {
    impl_->cache.assign(impl_->locations.size(), std::nullopt);
    // A dictionary refresh invalidates pending checks but leaves the
    // committed text, selection and input method session unchanged.
    ++impl_->spellGeneration;
    impl_->repaint();
}

std::vector<SpellRange> RichTextEditor::Impl::errors(std::size_t i) {
    if (!checker || checking || i >= cache.size()) return {};
    if (cache[i]) return cache[i]->ranges;
    const auto generation = std::pair{revision, spellGeneration};
    SpellCache result{block(i).text, {}};
    auto offsets = stops(block(i));
    WeakRef<RichTextEditor> alive(owner);
    checking = true;
    try {
        result.ranges = checker->checkBlock(result.text);
    } catch (...) {
        if (alive.alive()) checking = false;
        throw;
    }
    if (!alive.alive()) return {};
    checking = false;
    if (generation != std::pair{revision, spellGeneration}) return {};
    filterErrors(result.ranges, offsets);
    cache[i] = std::move(result);
    return cache[i]->ranges;
}

void RichTextEditor::Impl::filterErrors(std::vector<SpellRange>& ranges,
                                        const std::vector<std::size_t>& offsets) {
    auto boundary = [&](auto n) { return std::binary_search(offsets.begin(), offsets.end(), n); };
    std::erase_if(ranges, [&](SpellRange s) {
        return !s.length || !boundary(s.start) || s.length > offsets.back() - s.start ||
               !boundary(s.start + s.length);
    });
}

std::optional<SpellRange> RichTextEditor::spellErrorAt(DocPos p) const {
    for (auto range : impl_->errors(p.blockIndex))
        if (p.utf8Offset >= range.start && p.utf8Offset - range.start < range.length) return range;
    return {};
}

std::vector<std::string> RichTextEditor::spellSuggestionsAt(DocPos p) const {
    auto error = spellErrorAt(p);
    if (!error) return {};
    auto text = impl_->block(p.blockIndex).text.substr(error->start, error->length);
    return impl_->checker->suggestions(text);
}

bool RichTextEditor::replaceSpellRange(std::size_t i, SpellRange range, std::string_view replacement) {
    auto& d = *impl_;
    DocPos start{i, range.start};
    if (isProtectedTableAt(start) || spellErrorAt(start) != range) return false;
    auto& b = d.block(i);
    if (!simple(b)) return false;
    auto text = clean(replacement);
    auto before = d.capture(i, i);
    auto style = styleAt(b, range.start);
    d.state.anchor = start;
    d.state.caret = {i, range.start + range.length};
    auto target = d.splice({styled(std::move(text), style)}, true);
    d.state.anchor = d.state.caret = target;
    d.state.style = std::move(style);
    d.commit(std::move(before));
    return true;
}

const RichLayout& RichTextEditor::layout() const { return impl_->view.layout(); }

gfx::PointF RichTextEditor::scrollOffset() const { return impl_->view.scrollOffset(); }

gfx::RectF RichTextEditor::Impl::structuralCursor() const {
    const auto index = state.caret.blockIndex;
    const auto& layout = view.layout();
    // A rule owns a fill but no run. Identify its slot independently of color.
    if (block(index).kind == BlockKind::Hr) {
        auto slot = locations[index].structuralFills;
        for (const auto& run : layout.runs()) {
            if (run.start.blockIndex >= index) break;
            if (run.style.background) ++slot;
        }
        if (slot < layout.fills().size()) {
            auto rect = layout.fills()[slot].rect;
            return {rect.x, rect.y, 1, rect.height};
        }
    }
    for (const auto& r : layout.runs())
        if (r.start.blockIndex > index) return {r.rect.x, r.rect.y - 1, 1, 1};
    return {0, std::max(0.f, layout.height() - 1), 1, 1};
}

namespace {
// adjacentLine has already chosen the cell. Other cells can share its entire y range.
DocPos hitLine(const RichLayout& layout, const LineBox& line, float x) {
    const auto& runs = layout.runs();
    auto first = runs.begin() + line.firstRun;
    auto distance = [x](const InlineRun& r) {
        return std::max({0.f, r.rect.x - x, x - r.rect.right()});
    };
    auto match = std::ranges::min_element(first, first + line.runCount, {}, distance);
    if (match->marker) return match->start;
    float local = x - match->rect.x;
    if (match->image) return local < match->rect.width / 2 ? match->start : match->end;
    auto pos = match->start;
    pos.utf8Offset += match->shaped.hitTest(local * layout.scale());
    return pos;
}

} // namespace

gfx::RectF RichTextEditor::Impl::cursor(const LineBox** active) const {
    const auto& layout = view.layout();
    auto p = preview ? preview->cursor : state.caret;
    auto match = layout.caretRun(p, active);
    if (!match) return structuralCursor();
    const auto& r = *match;
    float dx = float(r.shaped.caretX26_6(p.utf8Offset - r.start.utf8Offset)) / (64 * layout.scale());
    if (r.image) dx = p == r.end ? r.rect.width : 0;
    return {std::min(r.rect.x + dx, std::max(0.f, layout.width() - 1)), r.rect.y, 1, r.rect.height};
}

gfx::RectF RichTextEditor::Impl::screen(gfx::RectF r) const {
    auto offset = view.scrollOffset();
    r.x += view.bounds.x - offset.x;
    r.y += view.bounds.y - offset.y;
    return r;
}

gfx::PointF RichTextEditor::Impl::local(float x, float y) const {
    return view.scrollOffset() + gfx::PointF{x - view.bounds.x, y - view.bounds.y};
}

void RichTextEditor::Impl::prepare(ui::UiContext& ctx) {
    auto box = owner.bounds;
    if (ctx.compactMetrics()) {
        box = ui::inset(box, 9, 7);
        box.width = std::max(0.f, box.width - ui::detail::VerticalBar::gutter);
    }
    const bool resized = view.bounds.width != box.width || view.bounds.height != box.height;
    if (resized && !reveal && !view.layout().lines().empty())
        reveal = !screen(cursor()).intersected(view.clippedBounds).empty();
    view.bounds = box;
    view.clippedBounds = box.intersected(owner.clippedBounds);
    view.ensureLayout(ctx);
    if (!std::exchange(reveal, false)) return;
    auto c = screen(cursor());
    float dx = std::min(0.f, c.x - box.x) + std::max(0.f, c.right() - box.right());
    float dy = std::min(0.f, c.y - box.y) + std::max(0.f, c.bottom() - box.bottom());
    view.offset_ = view.boundedOffset(view.offset_ + gfx::PointF{dx, dy});
}

void RichTextEditor::Impl::underline(gfx::Painter& p, ui::UiContext& ctx, gfx::RectF r) const {
    auto box = ctx.physical(screen(r));
    float w = std::max(1.f, ctx.scale);
    box.y = box.bottom() - w;
    box.height = w;
    box = box.intersected(ctx.physical(owner.clippedBounds));
    if (box.empty()) return;
    p.pushClip(box);
    box.height = 3 * w;
    p.strokeDashedRect(box, Color{220, 30, 30}, w, 2 * w, 2 * w);
    p.popClip();
}

std::vector<std::size_t> RichTextEditor::Impl::visibleBlocks() const {
    std::vector<std::size_t> blocks;
    const auto top = view.scrollOffset().y + view.clippedBounds.y - view.bounds.y;
    for (const auto& run : view.layout().visibleRuns(top, top + view.clippedBounds.height)) {
        auto i = run.start.blockIndex;
        if (run.marker || (!blocks.empty() && blocks.back() == i)) continue;
        if (!screen(run.rect).intersected(owner.clippedBounds).empty()) blocks.push_back(i);
    }
    return blocks;
}

void RichTextEditor::Impl::paintRanges(gfx::Painter& p, ui::UiContext& ctx, std::size_t i,
                                       std::span<const SpellRange> ranges) const {
    if (ranges.empty()) return;
    const auto& layout = view.layout();
    const float top = view.scrollOffset().y;
    const auto visible = layout.visibleRuns(top, top + view.bounds.height);
    if (visible.empty()) return;
    const auto start = layout.textBlockFirstRun_[i];
    const auto first = std::max(start, std::size_t(visible.data() - layout.runs().data()));
    const auto last = std::min(start + layout.textBlockRunCount_[i],
                               std::size_t(visible.data() - layout.runs().data()) + visible.size());
    if (first >= last) return;
    auto runs = std::span(layout.runs()).subspan(first, last - first);
    // A forward cursor serves the usual sorted, non-overlapping errors.
    // Preserve visual order for bidi and checker-defined range ordering.
    const bool ordered = std::ranges::is_sorted(runs, {}, &InlineRun::start) &&
                         std::ranges::is_sorted(ranges, {}, &SpellRange::start);
    for (auto range : ranges) {
        DocPos a{i, range.start}, b{i, range.start + range.length};
        auto candidates = runs;
        if (ordered) {
            while (!runs.empty() && runs.front().end <= a) runs = runs.subspan(1);
            auto stop = std::find_if(runs.begin(), runs.end(), [b](const auto& run) { return run.start >= b; });
            candidates = runs.first(std::size_t(stop - runs.begin()));
        }
        for (auto r : layout.visibleSelection(a, b, candidates)) underline(p, ctx, r);
    }
}

bool RichTextEditor::Impl::paintErrors(gfx::Painter& p, ui::UiContext& ctx) {
    if (!checker) return true;
    WeakRef<RichTextEditor> alive(owner);
    const auto generation = std::pair{revision, spellGeneration};
    // A checker may trigger a new layout. Never retain run iterators across it.
    for (auto i : visibleBlocks()) {
        auto ranges = errors(i);
        if (!alive.alive() || preview || generation != std::pair{revision, spellGeneration}) return false;
        paintRanges(p, ctx, i, ranges);
    }
    return true;
}

void RichTextEditor::paint(gfx::Painter& p, ui::UiContext& ctx) {
    auto& d = *impl_;
    d.prepare(ctx);
    if (ctx.compactMetrics()) {
        ctx.surface(p, bounds, ctx.theme.surface, 0, states.focused ? ctx.theme.focusRing : ctx.theme.border);
        d.scrollBar().paint(p, ctx, d.scrollGrab >= 0);
    }
    d.view.paint(p, ctx);
    p.pushClip(ctx.physical(d.view.clippedBounds));
    auto color = ctx.theme.selection;
    color.a = std::min<std::uint8_t>(color.a, 110);
    if (d.preview) d.paintPreview(p, ctx);
    else if (hasSelection()) {
        auto top = d.view.scrollOffset().y;
        auto runs = layout().visibleRuns(top, top + d.view.bounds.height);
        for (auto r : layout().visibleSelection(anchor(), caret(), runs)) ctx.fill(p, d.screen(r), color);
    }
    if ((d.preview || d.paintErrors(p, ctx)) && states.focused) d.paintCaret(p, ctx);
    p.popClip();
}

void RichTextEditor::Impl::paintCaret(gfx::Painter& p, ui::UiContext& ctx) {
    auto c = screen(cursor());
    if (ctx.window) ctx.window->setImeCursorRect(c);
    if (!preview || !preview->hidden) ctx.fill(p, c, ctx.theme.text);
}

std::optional<DocPos> RichTextEditor::Impl::position(std::size_t offset) const {
    if (offset > owner.value.size()) return {};
    auto it = std::upper_bound(locations.begin(), locations.end(), offset,
                               [](auto byte, const Location& loc) { return byte < loc.plainOffset; });
    if (it == locations.begin()) return {};
    --it;
    DocPos p{std::size_t(it - locations.begin()), offset - it->plainOffset};
    if (clamp(p) != p) return {};
    return p;
}

std::optional<RichTextEditor::Impl::InputRange>
RichTextEditor::Impl::inputRange(std::optional<window::TextInputRange> range) const {
    if (!range) {
        if (!replaceable()) return {};
        if (preview) return InputRange{preview->start, preview->replacedEnd};
        return InputRange{first(), last()};
    }
    auto a = position(range->start), b = position(range->end);
    if (!a || !b || *b < *a || !replaceable(a->blockIndex, b->blockIndex)) return {};
    return InputRange{*a, *b};
}

void RichTextEditor::Impl::showDocument(std::optional<std::size_t> dirty) {
    view.invalidateEdit(dirty);
    reveal = true;
    repaint();
}

void RichTextEditor::Impl::clearPreview() {
    if (!preview) return;
    auto pending = std::move(*preview);
    preview.reset();
    replaceBlocks(*pending.parent, pending.first, pending.inserted, std::move(pending.original));
    showDocument(pending.dirty);
}

// Only the view's sibling range changes. Its parent vector lives until the
// overlay is removed, before any sync replaces the view document.
void RichTextEditor::Impl::overlay(Composition& pending, Blocks parts) {
    const auto& a = locations[pending.start.blockIndex];
    const auto& b = locations[pending.replacedEnd.blockIndex];
    pending.parent = &view.document_.blocks;
    if (a.parent != &state.doc.blocks) {
        Index mirror;
        mirror.visit(view.document_.blocks);
        pending.parent = mirror.entries[pending.start.blockIndex].parent;
    }
    auto& siblings = *pending.parent;
    auto count = siblings.empty() ? 0 : b.index + 1 - a.index;
    pending.first = a.index;
    pending.inserted = parts.size();
    if (a.top == b.top && count == parts.size()) pending.dirty = a.top;
    auto it = siblings.begin() + pending.first;
    pending.original.assign(std::make_move_iterator(it), std::make_move_iterator(it + count));
    replaceBlocks(siblings, pending.first, count, std::move(parts));
}

static DocPos previewPosition(DocPos start, std::string_view text) {
    for (char c : text) {
        if (c == '\n') start = {start.blockIndex + 1, 0};
        else ++start.utf8Offset;
    }
    return start;
}

static bool validInputSize(std::string_view text) {
    return text.size() <= maxPaste && std::count(text.begin(), text.end(), '\n') < int(maxParts);
}

bool RichTextEditor::Impl::showPreview(const window::ImePreeditEvent& event, InputRange range, bool hidden) {
    history.run = EditRun::None;
    if (event.text.empty()) {
        clearPreview();
        return true;
    }
    if (!validInputSize(event.text)) return false;
    auto text = clean(event.text);
    if (text.empty() || !validInputSize(text)) return false;
    auto parts = paragraphs(text, state.style).blocks;
    Composition pending{};
    pending.start = range.first;
    pending.replacedEnd = range.second;
    pending.end = prepareParts(parts, true, range.first, range.second);
    const auto prefix = clean(std::string_view(event.text).substr(0, event.cursorEnd));
    pending.cursor = std::min(previewPosition(range.first, prefix), pending.end);
    pending.hidden = hidden;
    clearPreview();
    overlay(pending, std::move(parts));
    preview = std::move(pending);
    showDocument(preview->dirty);
    isolateCommit = true;
    return true;
}

void RichTextEditor::Impl::paintPreview(gfx::Painter& p, ui::UiContext& ctx) {
    for (auto r : view.layout().selectionRects(preview->start, preview->end)) {
        const auto box = screen(r);
        ctx.fill(p, {box.x, box.bottom() - 1, box.width, 1}, ctx.theme.accent);
    }
}

ui::TextInputDocument RichTextEditor::textInputDocument() const {
    const auto& d = *impl_;
    return {value, d.flat(anchor()), d.flat(caret()), d.revision, !d.replaceable(), true};
}

std::uint32_t RichTextEditor::semanticActions() const {
    return Widget::semanticActions() | ui::actionBit(ui::SemanticAction::SetTextSelection);
}

std::optional<ui::A11yTextInfo> RichTextEditor::semanticTextInfo() const {
    if (impl_->semantic && impl_->semanticRevision == impl_->revision) return impl_->semantic;
    const auto doc = textInputDocument();
    ui::A11yTextInfo info{doc.cursor, doc.anchor, doc.text.size(), false, doc.readOnly, true};
    for (const auto& location : impl_->locations) {
        for (const auto& span : location.read().spans) {
            const auto& style = span.style;
            const auto start = location.plainOffset + span.start;
            info.ranges.push_back({start, start + span.length, style.bold, style.italic, style.underline,
                                   style.monospace, !style.href.empty()});
        }
    }
    impl_->semanticRevision = impl_->revision;
    impl_->semantic = std::move(info);
    return impl_->semantic;
}

bool RichTextEditor::setTextInputSelection(std::size_t anchor, std::size_t cursor) {
    const auto a = impl_->position(anchor), b = impl_->position(cursor);
    if (!a || !b) return false;
    setSelection(*a, *b);
    return true;
}

void RichTextEditor::Impl::eraseInterval(DocPos start, DocPos finish) {
    if (start == finish) return;
    state.anchor = start;
    state.caret = finish;
    state.anchor = state.caret = splice({Block{}}, true);
    index();
}

bool RichTextEditor::Impl::trimSelection(InputRange range) {
    const auto start = first(), finish = last();
    if (range.first > start || range.second < finish) return false;
    const auto delta = flat(start) - flat(range.first);
    const auto a = flat(state.anchor) - delta, b = flat(state.caret) - delta;
    auto before = capture(range.first.blockIndex, range.second.blockIndex);
    // Erase right to left so the first interval's coordinates stay stable.
    // Both splices retain the original spans inside the selection.
    eraseInterval(finish, range.second);
    eraseInterval(range.first, start);
    auto anchor = position(a), cursor = position(b);
    if (!anchor || !cursor) {
        rollback(std::move(before));
        return false;
    }
    state.anchor = *anchor;
    state.caret = *cursor;
    commit(std::move(before));
    return true;
}

bool RichTextEditor::Impl::commitInput(const window::TextInputEdit& edit, InputRange range) {
    if (edit.preserveSelection) return trimSelection(range);
    auto text = clean(*edit.commit);
    if (!validInputSize(text) || (text.empty() && !edit.commit->empty())) return false;
    return replace(paragraphs(text, state.style).blocks, {.inputRange = range});
}

bool RichTextEditor::applyTextInput(const window::TextInputEdit& edit, ui::UiContext& ctx) {
    return ui::detail::EditorInput::dispatch(*this, edit, ctx);
}

bool RichTextEditor::applyNativeEdit(const window::TextInputEdit& edit, ui::UiContext& ctx) {
    auto& d = *impl_;
    if (!ui::detail::EditorInput::current(*this, edit.target, textInputDocument(), ctx)) return false;
    auto range = d.inputRange(edit.replacement);
    if (!range) return false;
    if (edit.changesDocument()) {
        WeakRef<RichTextEditor> self(*this);
        if (!d.commitInput(edit, *range)) return false;
        if (!self.alive() || d.revision != edit.target.revision + 1 || !states.focused) return true;
        range = Impl::InputRange{d.first(), d.last()};
    }
    if (edit.preedit) return d.showPreview(*edit.preedit, *range, edit.hideCursor);
    d.clearPreview();
    return true;
}

bool RichTextEditor::onPreedit(const window::ImePreeditEvent& e, ui::UiContext& ctx) {
    if (auto edit = ui::detail::EditorInput::take(*this, e, ctx)) return applyNativeEdit(*edit, ctx);
    auto range = impl_->inputRange({});
    return range && impl_->showPreview(e, *range, false);
}

bool RichTextEditor::onText(const window::TextInputEvent& e, ui::UiContext& ctx) {
    if (auto edit = ui::detail::EditorInput::take(*this, e, ctx)) return applyNativeEdit(*edit, ctx);
    impl_->clearPreview();
    auto text = clean(e.text);
    if (text.find('\n') != text.npos) return pastePlain(text);
    return impl_->insert(std::move(text), !impl_->isolateCommit);
}

void RichTextEditor::Impl::navigate(Key key, bool control, bool extend, ui::UiContext& ctx) {
    bool forward = movesForward(key);
    if (key == Key::Left || key == Key::Right) {
        auto pos = step(forward, control);
        if (!extend && owner.hasSelection()) pos = forward ? last() : first();
        owner.setCaret(pos, extend);
        return;
    }
    if (control && (key == Key::Home || key == Key::End)) {
        owner.setCaret(forward ? end() : DocPos{}, extend);
        return;
    }
    owner.setCaret(lineMove(key, forward, ctx), extend);
}

// Cell contents are laid out in source order, so adjacent entries in lines()
// can share a row or belong to different vertical bands in the same row.
const LineBox* RichTextEditor::Impl::adjacentLine(gfx::RectF band, float x, bool forward) const {
    const auto& layout = view.layout();
    const auto& index = layout.lineMaxBottom_;
    const auto edge = forward ? band.bottom() : band.y;
    auto [first, count] = index.range(edge, edge);
    auto i = forward ? first : first + count;
    const LineBox* target = nullptr;
    auto best = std::tuple{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity(),
                           layout.lines().size()};
    while (forward ? i < layout.lines().size() : i > 0) {
        const auto j = forward ? i++ : --i;
        if (remainingGap(index, j, edge, forward) > std::get<0>(best)) break;
        const auto& line = layout.lines()[j];
        auto box = line.rect;
        float gap = lineGap(box, edge, forward);
        if (gap < 0 || !sameColumn(line)) continue;
        auto distance = std::tuple{gap, std::max({0.f, box.x - x, x - box.right()}), j};
        if (distance < best) {
            best = distance;
            target = &line;
        }
    }
    return target;
}

DocPos RichTextEditor::Impl::lineMove(Key key, bool forward, ui::UiContext& ctx) {
    prepare(ctx);
    const auto& layout = view.layout();
    const LineBox* active = nullptr;
    auto c = cursor(&active);
    if (key == Key::Home || key == Key::End) {
        if (!active) return state.caret;
        DocPos start = state.caret, finish = state.caret;
        for (std::size_t i = 0; i < active->runCount; ++i) {
            const auto& r = layout.runs()[active->firstRun + i];
            if (r.marker) continue;
            start = std::min(start, r.start);
            finish = std::max(finish, r.end);
        }
        return forward ? finish : start;
    }
    auto target = adjacentLine(active ? active->rect : c, c.x, forward);
    if (!target) return state.caret;
    return hitLine(layout, *target, c.x);
}

bool RichTextEditor::Impl::shortcut(Key key, ui::UiContext& ctx) {
    switch (key) {
    case Key::A: owner.selectAll(); break;
    case Key::C: owner.copy(ctx); break;
    case Key::X: owner.cut(ctx); break;
    case Key::V: owner.paste(ctx); break;
    case Key::Z: owner.undo(); break;
    case Key::Y: owner.redo(); break;
    case Key::B: owner.toggleBold(); break;
    case Key::I: owner.toggleItalic(); break;
    case Key::U: owner.toggleUnderline(); break;
    default: return false;
    }
    return true;
}

namespace {
Key shiftedKey(Key key, bool shift) { return shift && key == Key::Z ? Key::Y : key; }
} // namespace

bool RichTextEditor::Impl::editKey(const window::KeyEvent& e, ui::UiContext& ctx,
                                   bool control, bool shift) {
    if (e.key == Key::Tab) return tab(e.mods);
    if (e.key == Key::Backspace || e.key == Key::Delete) {
        erase(e.key == Key::Delete, control);
        return true;
    }
    if (e.key == Key::Return) {
        enter(shift);
        return true;
    }
    if (control) return shortcut(shiftedKey(e.key, shift), ctx);
    return !e.text.empty() && owner.onText(window::TextInputEvent{e.text}, ctx);
}

bool RichTextEditor::onKey(const window::KeyEvent& e, ui::UiContext& ctx) {
    if (!e.pressed) return false;
    if (impl_->preview) {
        if (e.key == Key::Escape) {
            ++impl_->revision;
            impl_->clearPreview();
            impl_->repaint();
        }
        return true;
    }
    const bool control = !(e.mods & window::ModAlt) && (e.mods & (window::ModCtrl | window::ModSuper));
    const bool shift = e.mods & window::ModShift;
    if (e.key >= Key::Left && e.key <= Key::End) {
        impl_->navigate(e.key, control, shift, ctx);
        return true;
    }
    return impl_->editKey(e, ctx, control, shift);
}

void RichTextEditor::Impl::selectWord(DocPos pos) {
    auto& b = block(pos.blockIndex);
    if (b.text.empty()) return owner.setCaret(pos);
    auto at = clamp(pos).utf8Offset;
    if (at == b.text.size()) at = cluster(b, at, false);
    if (at && !word(b.text, at)) at = cluster(b, at, false);
    auto finish = cluster(b, at, true);
    if (word(b.text, at)) {
        at = previousWord(b, finish);
        while (finish < b.text.size() && word(b.text, finish)) finish = cluster(b, finish, true);
    }
    owner.setSelection({pos.blockIndex, at}, {pos.blockIndex, finish});
}

window::CursorShape RichTextEditor::cursorShape() const { return window::CursorShape::Text; }

bool RichTextEditor::onPointer(const window::PointerButtonEvent& e, ui::UiContext& ctx) {
    auto& d = *impl_;
    d.prepare(ctx);
    if (d.scrollPointer(e, ctx)) return true;
    auto local = d.local(e.x, e.y);
    auto link = ui::contains(clippedBounds, e.x, e.y) ? layout().linkAt(local) : std::string{};
    const auto pos = d.pointerPosition(local, e.pressed);
    if (e.button == window::MouseButton::Right && e.pressed) {
        contextMenuRequested.emit({e.x, e.y}, pos);
        return true;
    }
    if (e.button != window::MouseButton::Left) return false;
    if (e.pressed) {
        states.pressed = true;
        d.pressedLink = link;
        d.multiClick = e.clickCount >= 2;
        d.click(pos, e);
        return true;
    }
    if (!states.pressed) return false;
    bool activate = !link.empty() && link == d.pressedLink;
    onCancel();
    if (activate) linkActivated.emit(std::move(link));
    return true;
}

bool RichTextEditor::onMove(const window::PointerMoveEvent& e, ui::UiContext& ctx) {
    if (!states.pressed || impl_->multiClick) return false;
    impl_->prepare(ctx);
    if (impl_->scrollGrab >= 0) {
        impl_->dragScroll(e.y);
        return true;
    }
    impl_->pressedLink.clear();
    setCaret(layout().hitTest(impl_->local(e.x, e.y)), true);
    return true;
}

bool RichTextEditor::canConsumeScroll(float dx, float dy) const {
    return impl_->view.canConsumeScroll(dx, dy);
}

bool RichTextEditor::onScroll(const window::ScrollEvent& e, ui::UiContext& ctx) {
    if (e.mods & window::ModCtrl) return false;
    impl_->prepare(ctx);
    return impl_->view.onScroll(e, ctx);
}

void RichTextEditor::onCancel() {
    impl_->scrollGrab = -1;
    Widget::onCancel();
    impl_->multiClick = false;
    impl_->pressedLink.clear();
    impl_->clearPreview();
    impl_->isolateCommit = false;
}

void RichTextEditor::onFocus(bool focused) {
    impl_->history.run = EditRun::None;
    if (!focused) onCancel();
    impl_->reveal = focused;
    impl_->repaint();
}

} // namespace nuski::richtext
