// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/text_controls.h>

#include "../gfx/text_wrap.h"
#include "editor_input.h"
#include "text_metrics.h"
#include "vertical_bar.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace nuski::ui {
namespace {
constexpr float lineHeight = 21;
constexpr Clock::Time kUndoCoalesceWindow{500};
constexpr std::size_t kMaxUndoBytes = 4u * 1024u * 1024u;
constexpr std::size_t kMaxPendingChanges = 16;
constexpr std::size_t kDirtyRow = std::numeric_limits<std::size_t>::max();

uint64_t hashBytes64(std::string_view s) noexcept {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char ch : s) {
        h ^= ch;
        h *= 1099511628211ull;
    }
    return h;
}

bool aliasesString(const std::string& target, std::string_view input) noexcept {
    if (input.empty() || target.empty()) return false;
    const char* tBegin = target.data();
    const char* tEnd = tBegin + target.size();
    const char* iBegin = input.data();
    const char* iEnd = iBegin + input.size();
    const std::less<const char*> lt;
    return lt(iBegin, tEnd) && lt(tBegin, iEnd);
}

void patchValue(std::string& value, size_t start, size_t count, std::string_view input,
                bool fullReplace) {
    if (aliasesString(value, input)) {
        std::string copy(input);
        if (fullReplace) value.assign(copy);
        else value.replace(start, count, copy);
        return;
    }
    if (fullReplace) value.assign(input);
    else value.replace(start, count, input);
}

void shiftRow(LineEdit::VisualLine& row, size_t removed, size_t added) noexcept {
    row.logicalStart = row.logicalStart - removed + added;
    if (row.start != kDirtyRow) row.start = row.start - removed + added;
    row.end = row.end - removed + added;
}

bool validChange(const std::vector<LineEdit::VisualLine>& rows,
                 size_t start, size_t removed) noexcept {
    return !rows.empty() && start <= rows.back().end && removed <= rows.back().end - start;
}

std::pair<size_t, size_t> dirtyRowRange(const std::vector<LineEdit::VisualLine>& rows,
                                        size_t start, size_t removed) {
    const auto firstIt = std::ranges::lower_bound(rows, start, {}, &LineEdit::VisualLine::end);
    size_t first = size_t(firstIt - rows.begin());
    if (first >= rows.size()) return {first, first};
    while (first > 0 && rows[first - 1].logicalStart == rows[first].logicalStart) --first;
    const auto lastIt = std::ranges::upper_bound(rows, start + removed, {},
                                                 &LineEdit::VisualLine::logicalStart);
    return {first, size_t(lastIt - rows.begin())};
}

bool markDirty(std::vector<LineEdit::VisualLine>& rows,
               size_t start, size_t removed, size_t added) {
    if (!validChange(rows, start, removed)) return false;
    const auto [first, last] = dirtyRowRange(rows, start, removed);
    if (first >= rows.size() || last <= first) return false;
    const size_t spanStart = rows[first].logicalStart;
    const size_t spanEnd = rows[last - 1].end - removed + added;
    rows[first] = {spanStart, kDirtyRow, spanEnd, true};
    if (last > first + 1) {
        rows.erase(rows.begin() + std::ptrdiff_t(first + 1), rows.begin() + std::ptrdiff_t(last));
    }
    for (size_t i = first + 1; i < rows.size(); ++i) shiftRow(rows[i], removed, added);
    return true;
}

const LineEdit::VisualLine* adjacentRow(std::span<const LineEdit::VisualLine> rows,
                                        size_t index, bool back) {
    if (back) return index ? &rows[index - 1] : nullptr;
    return index + 1 < rows.size() ? &rows[index + 1] : nullptr;
}

size_t enterRow(const LineEdit::VisualLine& row, const gfx::ShapedRun& run, size_t cursor,
                bool back, gfx::CaretAffinity& affinity) {
    affinity = back ? gfx::CaretAffinity::Upstream : gfx::CaretAffinity::Downstream;
    if (run.stops.empty()) return back ? row.end : row.start;
    const bool fromRight = back != run.isRtl();
    const auto& edge = fromRight ? run.stops.back() : run.stops.front();
    affinity = edge.affinity;
    // A soft wrap normally shares one byte offset. Skip that duplicate stop,
    // but keep a distinct visual edge when the adjacent run reverses direction.
    if (row.start + edge.byte != cursor) return row.start + edge.byte;
    return row.start + run.visualStepCaret(edge.byte, fromRight ? -1 : 1, &affinity);
}

size_t crossNewline(std::string_view value, size_t start, size_t end, size_t cursor,
                    bool back, gfx::CaretAffinity& affinity) {
    if (back && start > 0) {
        affinity = gfx::CaretAffinity::Upstream;
        return start - 1;
    }
    if (!back && end < value.size()) {
        affinity = gfx::CaretAffinity::Downstream;
        return end + 1;
    }
    return cursor;
}

bool hasClock(const UiContext* c) noexcept {
    return c && c->loop;
}

bool canCopySelection(bool passwordMode, size_t anchor, size_t cursor) noexcept {
    return !passwordMode && anchor != cursor;
}

bool canUseCoalesceInput(bool passwordMode, bool undoEmpty, bool clockAvailable,
                         bool collapsed, bool token) noexcept {
    return !passwordMode && !undoEmpty && clockAvailable && collapsed && token;
}

bool coalesceEditReusable(bool coalesceable, bool hasTime) noexcept {
    return coalesceable && hasTime;
}

bool coalesceWithinCapacity(std::size_t bufferBytes, std::size_t inputBytes,
                            std::size_t maxBytes) noexcept {
    return bufferBytes <= maxBytes && inputBytes <= maxBytes - bufferBytes;
}

bool newEditCoalesceable(bool passwordMode, bool hasTime, bool collapsed, bool token) noexcept {
    return !passwordMode && hasTime && collapsed && token;
}

Clock::Time editClockTime(UiContext* c, bool& hasTime) {
    hasTime = hasClock(c);
    return hasTime ? c->loop->now() : Clock::Time{};
}

enum class ClipboardCommand { None, Copy, Cut, Paste };

ClipboardCommand clipboardCommandForKey(Key key, bool shift) noexcept {
    if (shift) return ClipboardCommand::None;
    switch (key) {
    case Key::C:
        return ClipboardCommand::Copy;
    case Key::X:
        return ClipboardCommand::Cut;
    case Key::V:
        return ClipboardCommand::Paste;
    default:
        return ClipboardCommand::None;
    }
}

bool writableClipboardSelection(bool readOnly, bool hasSelection) noexcept {
    return !readOnly && hasSelection;
}

enum class CharClass { Space, Word, Punct };

bool isUnicodeLineBreak(char32_t cp) noexcept {
    return cp == U'\r' || cp == U'\n' || cp == 0x85 || cp == 0x2028 || cp == 0x2029;
}

std::string normalize(std::string_view input, bool multiline) {
    std::string result;
    result.reserve(input.size());
    for (size_t i = 0; i < input.size();) {
        const auto sc = gfx::decodeUtf8(input, i);
        if (sc.codepoint == U'\r' && sc.next_byte < input.size() && input[sc.next_byte] == '\n') {
            i = sc.next_byte;
            continue;
        }
        if (isUnicodeLineBreak(sc.codepoint)) {
            result.push_back(multiline ? '\n' : ' ');
        } else {
            result.append(input.substr(i, sc.next_byte - i));
        }
        i = sc.next_byte;
    }
    return result;
}

size_t boundary(std::string_view s, size_t offset) {
    if (!offset || offset >= s.size()) return std::min(offset, s.size());
    const auto start = gfx::prevGraphemeCluster(s, offset);
    return gfx::nextGraphemeCluster(s, start);
}

size_t lineStart(std::string_view s, size_t pos) {
    return pos ? s.rfind('\n', pos - 1) + 1 : 0;
}

size_t lineEnd(std::string_view s, size_t pos) {
    return std::min(s.find('\n', pos), s.size());
}

bool isAsciiSpace(char32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\v' || cp == '\f';
}

bool isAsciiWord(char32_t cp) {
    return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '_';
}

CharClass classify(char32_t cp) {
    if (isAsciiSpace(cp)) return CharClass::Space;
    if (cp >= 0x80 || isAsciiWord(cp)) return CharClass::Word;
    return CharClass::Punct;
}

CharClass classAt(std::string_view s, size_t pos) {
    return classify(gfx::decodeUtf8(s, pos).codepoint);
}

size_t prevWord(std::string_view s, size_t pos) {
    pos = std::min(pos, s.size());
    while (pos > 0) {
        const size_t prev = gfx::prevGraphemeCluster(s, pos);
        if (classAt(s, prev) != CharClass::Space) break;
        pos = prev;
    }
    if (pos == 0) return 0;
    const CharClass cls = classAt(s, gfx::prevGraphemeCluster(s, pos));
    while (pos > 0) {
        const size_t prev = gfx::prevGraphemeCluster(s, pos);
        if (classAt(s, prev) != cls) break;
        pos = prev;
    }
    return pos;
}

size_t nextWord(std::string_view s, size_t pos) {
    pos = std::min(pos, s.size());
    while (pos < s.size() && classAt(s, pos) == CharClass::Space)
        pos = gfx::nextGraphemeCluster(s, pos);
    if (pos >= s.size()) return s.size();
    const CharClass cls = classAt(s, pos);
    while (pos < s.size() && classAt(s, pos) == cls)
        pos = gfx::nextGraphemeCluster(s, pos);
    return pos;
}

std::pair<size_t, size_t> wordRange(std::string_view s, size_t pos) {
    const size_t ls = lineStart(s, pos);
    const size_t le = lineEnd(s, pos);
    if (ls == le) return {ls, ls};
    if (pos >= le) pos = gfx::prevGraphemeCluster(s, le);
    const CharClass cls = classAt(s, pos);
    size_t a = pos;
    while (a > ls) {
        const size_t prev = gfx::prevGraphemeCluster(s, a);
        if (classAt(s, prev) != cls) break;
        a = prev;
    }
    size_t b = gfx::nextGraphemeCluster(s, pos);
    while (b < le && classAt(s, b) == cls)
        b = gfx::nextGraphemeCluster(s, b);
    return {a, b};
}

std::string_view maskGlyph(const gfx::FontCollection& fonts) {
    const auto faceId = fonts.resolve(0x2022);
    return fonts.face(faceId).glyphId(0x2022) ? std::string_view("\xe2\x80\xa2") : std::string_view("*");
}

size_t graphemeCount(std::string_view s, size_t limit) {
    const size_t end = std::min(limit, s.size());
    size_t count = 0;
    for (size_t pos = 0; pos < end; ++count)
        pos = gfx::nextGraphemeCluster(s, pos);
    return count;
}

size_t byteAtGrapheme(std::string_view s, size_t index) {
    size_t pos = 0;
    for (size_t i = 0; i < index && pos < s.size(); ++i)
        pos = gfx::nextGraphemeCluster(s, pos);
    return pos;
}

std::string maskString(std::string_view s, std::string_view glyph) {
    const size_t count = graphemeCount(s, s.size());
    std::string out;
    out.reserve(count * glyph.size());
    for (size_t i = 0; i < count; ++i) out.append(glyph);
    return out;
}

bool isSingleGrapheme(std::string_view s) {
    return !s.empty() && gfx::nextGraphemeCluster(s, 0) == s.size();
}

bool isCoalesceableToken(std::string_view s) {
    return s != "\n" && isSingleGrapheme(s);
}

bool withinCoalesceWindow(Clock::Time prev, Clock::Time now) {
    return now >= prev && (now - prev) <= kUndoCoalesceWindow;
}

float caretX(const gfx::ShapedRun& run, size_t byteOffset, float scale,
             gfx::CaretAffinity affinity = gfx::CaretAffinity::Downstream) {
    if (!(scale > 0.f)) return 0.f;
    return float(double(run.caretX26_6(byteOffset, affinity)) / 64.0 / scale);
}

size_t stepLineDown(std::string_view s, size_t start, int steps) {
    for (int i = 0; i < steps; ++i) {
        const size_t end = lineEnd(s, start);
        if (end == s.size()) break;
        start = end + 1;
    }
    return start;
}

size_t stepLineUp(std::string_view s, size_t start, int steps) {
    for (int i = 0; i < steps && start > 0; ++i)
        start = lineStart(s, start - 1);
    return start;
}

} // namespace

void GapBuffer::moveGap(size_t at) {
    if (start_ == end_) {
        start_ = end_ = at;
        return;
    }
    if (at < start_) {
        std::move_backward(bytes_.begin() + at, bytes_.begin() + start_, bytes_.begin() + end_);
        end_ -= start_ - at;
    } else if (at > start_) {
        const auto count = at - start_;
        std::move(bytes_.begin() + end_, bytes_.begin() + end_ + count, bytes_.begin() + start_);
        end_ += count;
    }
    start_ = at;
}

void GapBuffer::replace(size_t at, size_t count, std::string_view text) {
    if (at > size()) throw std::out_of_range("GapBuffer index");
    count = std::min(count, size() - at);
    moveGap(at);
    end_ += count;
    if (text.size() > end_ - start_) {
        const size_t growth = std::max(text.size(), size() / 2 + 64);
        bytes_.insert(bytes_.begin() + end_, growth, 0);
        end_ += growth;
    }
    std::copy(text.begin(), text.end(), bytes_.begin() + start_);
    start_ += text.size();
}

std::string GapBuffer::str() const {
    std::string result(bytes_.begin(), bytes_.begin() + start_);
    result.append(bytes_.begin() + end_, bytes_.end());
    return result;
}

bool GapBuffer::matches(std::string_view text) const noexcept {
    if (text.size() != size()) return false;
    const size_t prefix = start_;
    if (prefix > 0 && std::memcmp(bytes_.data(), text.data(), prefix) != 0) return false;
    const size_t suffix = bytes_.size() - end_;
    if (suffix > 0 && std::memcmp(bytes_.data() + end_, text.data() + prefix, suffix) != 0) {
        return false;
    }
    return true;
}

// Rows reference byte offsets. The bounded shape cache owns its keys, and a
// composition preview leaves the gap buffer and Widget::value committed.
struct LineEdit::VisualLayout {
    static constexpr size_t kShapeCacheCap = 128;
    static constexpr size_t kMaxCachedLineBytes = 16384;

    struct Key {
        float width, scale, fontSize;
        std::uint64_t fontRevision;
        gfx::BidiDirection direction;
        bool wrap;
        bool operator==(const Key&) const = default;
    };
    struct Change {
        size_t start, removed, added;
    };
    struct ShapeKey {
        uint64_t hash{};
        size_t len{};
        uint64_t fontRevision{};
        uint32_t fontSizeBits{};
        uint32_t scaleBits{};
        gfx::BidiDirection direction{gfx::BidiDirection::Auto};
        bool monospace{};
        bool passwordMode{};
        bool operator==(const ShapeKey&) const = default;
    };
    struct ShapeEntry {
        ShapeKey key{};
        std::string text;
        gfx::ShapedRun run;
        bool valid{};
        bool used{};
    };
    Key key{};
    std::vector<Change> pending_;
    std::optional<std::string> preview;
    bool isolateCommit{};
    std::vector<VisualLine> rows;
    std::vector<ShapeEntry> shapeCache;
    size_t shapeClock{};
    gfx::ShapedRun scratchRun;
    float height{};
    bool valid{}, reflowed{}, userScrolled{};

    void queue(Change change) {
        if (!valid) return;
        if (pending_.size() == kMaxPendingChanges) {
            pending_.clear();
            valid = false;
            return;
        }
        pending_.push_back(change);
    }

    void append(std::vector<VisualLine>& out, std::string_view text, size_t first,
                size_t last, const gfx::FontCollection& fonts) const;
    bool materializeDirty(std::string_view text, const gfx::FontCollection& fonts);
    bool rewrap(std::string_view text, const gfx::FontCollection& fonts);
    void update(Key next, std::string_view text, const gfx::FontCollection& fonts, bool matches);
    const gfx::ShapedRun* findShape(const ShapeKey& shapeKey, std::string_view line) noexcept;
    ShapeEntry& evictShapeSlot();
};

LineEdit::~LineEdit() = default;

LineEdit::LineEdit(std::string text) : LineEdit(std::move(text), false) {}

LineEdit::LineEdit(std::string text, bool multi)
    : Widget(multi ? SemanticRole::TextArea : SemanticRole::TextInput), multiline_(multi) {
    preferred = {200, multi ? 122.f : 0.f};
    states.focusable = true;
    focusVisual = FocusVisual::Custom;
    focusCornerRadius = 5;
    setText(std::move(text));
}

SizeF LineEdit::measure(float, float) {
    return sized({200, multiline_ ? 122.f : dense() ? 25.f : 34.f});
}

void LineEdit::clearHistory() noexcept {
    undo_.clear();
    redo_.clear();
    undoBytes_ = 0;
}

void LineEdit::setText(std::string text) {
    clearHistory();
    const auto input = normalize(text, multiline_);
    WeakRef<LineEdit> self(*this);
    apply(0, buffer_.size(), input, input.size(), input.size(), contextPtr());
    if (!self.alive()) return;
    if (!states.focused) {
        scrollX_ = scrollY_ = 0;
        reveal_ = false;
    }
}

// Widget::value is public. An assignment can invalidate both the offsets
// and the edit history even when the new string is the same length.
void LineEdit::reconcileValue() {
    if (buffer_.matches(value)) return;
    buffer_.replace(0, buffer_.size(), value);
    ++textRevision_;
    clearHistory();
    clearPreview();
    layout_.reset();
    anchor_ = boundary(value, anchor_);
    cursor_ = boundary(value, cursor_);
    affinity_ = gfx::CaretAffinity::Downstream;
    reveal_ = true;
}

void LineEdit::selectWithAffinity(size_t anchor, size_t cursor, gfx::CaretAffinity affinity,
                                  UiContext* c) {
    ++textRevision_;
    cursor_ = boundary(value, cursor);
    anchor_ = boundary(value, anchor);
    affinity_ = affinity;
    clearPreview();
    reveal_ = true;
    syncIme(c ? c : contextPtr());
}

void LineEdit::select(size_t anchor, size_t cursor) {
    reconcileValue();
    selectWithAffinity(anchor, cursor, gfx::CaretAffinity::Downstream, contextPtr());
}

std::string LineEdit::selectedText() const {
    const auto [a, b] = std::minmax(cursor_, anchor_);
    return a < value.size() ? value.substr(a, b - a) : std::string{};
}

void LineEdit::pushUndo(Edit edit) {
    if (passwordMode) {
        clearHistory();
        return;
    }
    redo_.clear();
    const std::size_t entryBytes = edit.removed.size() + edit.added.size();
    if (entryBytes > kMaxUndoBytes) {
        undo_.clear();
        undoBytes_ = 0;
        return;
    }
    while (undo_.size() >= 256 || undoBytes_ > kMaxUndoBytes - entryBytes) {
        undoBytes_ -= undo_.front().removed.size() + undo_.front().added.size();
        undo_.pop_front();
    }
    undo_.push_back(std::move(edit));
    undoBytes_ += entryBytes;
}

void LineEdit::breakCoalesce() {
    if (!undo_.empty()) undo_.back().coalesceable = false;
}

bool LineEdit::canCoalesce(size_t start, std::string_view input, UiContext* c) const {
    const bool collapsed = anchor_ == cursor_;
    const bool token = isCoalesceableToken(input);
    if (!canUseCoalesceInput(passwordMode, undo_.empty(), hasClock(c), collapsed, token)) return false;
    const auto& last = undo_.back();
    if (!coalesceEditReusable(last.coalesceable, last.hasTime)) return false;
    if (!coalesceWithinCapacity(undoBytes_, input.size(), kMaxUndoBytes)) return false;
    return last.start + last.added.size() == start && withinCoalesceWindow(last.time, c->loop->now());
}

void LineEdit::apply(size_t start, size_t count, std::string_view input, size_t anchor, size_t cursor,
                     UiContext* c) {
    ++textRevision_;
    if (passwordMode) clearHistory();
    const size_t oldSize = buffer_.size();
    const bool fullReplace = (start == 0 && count == oldSize);
    buffer_.replace(start, count, input);
    if (layout_) layout_->queue({start, count, input.size()});
    patchValue(value, start, count, input, fullReplace);
    cursor_ = boundary(value, cursor);
    anchor_ = boundary(value, anchor);
    affinity_ = gfx::CaretAffinity::Downstream;
    clearPreview();
    reveal_ = true;
    WeakRef<LineEdit> self(*this);
    changed.emit(value);
    if (!self.alive()) return;
    // A change listener can replace value directly before the IME reads it.
    if (states.focused && c && c->window) reconcileValue();
    syncIme(c);
}

void LineEdit::insert(std::string_view text) {
    reconcileValue();
    insertText(text, contextPtr());
}

void LineEdit::insertText(std::string_view text, UiContext* c) {
    if (readOnly) return;
    const auto input = normalize(text, multiline_);
    const size_t start = std::min(cursor_, anchor_);
    if (input.empty() && anchor_ == cursor_) return;
    const bool isolated = layout_ && layout_->isolateCommit;
    if (!isolated && canCoalesce(start, input, c)) {
        auto& last = undo_.back();
        last.added.append(input);
        undoBytes_ += input.size();
        last.time = c->loop->now();
        redo_.clear();
        const size_t end = start + input.size();
        apply(start, 0, input, end, end, c);
        return;
    }
    std::string removed = selectedText();
    const size_t removedLen = removed.size();
    bool hasTime = false;
    const Clock::Time now = editClockTime(c, hasTime);
    const bool coal = !isolated && newEditCoalesceable(passwordMode, hasTime, anchor_ == cursor_,
                                                       isCoalesceableToken(input));
    pushUndo({start, anchor_, cursor_, std::move(removed), input, now, hasTime, coal});
    const size_t end = start + input.size();
    apply(start, removedLen, input, end, end, c);
}

bool LineEdit::canUndo() const noexcept {
    return !readOnly && !passwordMode && !undo_.empty() && buffer_.matches(value);
}

bool LineEdit::canRedo() const noexcept {
    return !readOnly && !passwordMode && !redo_.empty() && buffer_.matches(value);
}

void LineEdit::undoWithContext(UiContext* c) {
    if (passwordMode) {
        clearHistory();
        return;
    }
    if (readOnly || undo_.empty()) return;
    undoBytes_ -= undo_.back().removed.size() + undo_.back().added.size();
    redo_.push_back(std::move(undo_.back()));
    undo_.pop_back();
    auto& e = redo_.back();
    apply(e.start, e.added.size(), e.removed, e.anchor, e.cursor, c ? c : contextPtr());
}

void LineEdit::redoWithContext(UiContext* c) {
    if (passwordMode) {
        clearHistory();
        return;
    }
    if (readOnly || redo_.empty()) return;
    const std::size_t entryBytes = redo_.back().removed.size() + redo_.back().added.size();
    undo_.push_back(std::move(redo_.back()));
    redo_.pop_back();
    undoBytes_ += entryBytes;
    auto& e = undo_.back();
    e.coalesceable = false;
    const auto end = e.start + e.added.size();
    auto first = std::min(e.anchor, e.cursor);
    auto anchor = e.keepSelection ? e.start + (e.anchor - first) : end;
    auto cursor = e.keepSelection ? e.start + (e.cursor - first) : end;
    apply(e.start, e.removed.size(), e.added, anchor, cursor, c ? c : contextPtr());
}

void LineEdit::undo() {
    reconcileValue();
    undoWithContext(contextPtr());
}

void LineEdit::redo() {
    reconcileValue();
    redoWithContext(contextPtr());
}

void LineEdit::eraseRange(size_t start, size_t end, size_t oldAnchor, size_t oldCursor, UiContext* c) {
    if (readOnly || start >= end) return;
    std::string removed = value.substr(start, end - start);
    const size_t removedLen = removed.size();
    pushUndo({start, oldAnchor, oldCursor, std::move(removed), {}, {}, false, false});
    apply(start, removedLen, {}, start, start, c);
}

void LineEdit::erase(bool previous, UiContext* c) {
    if (readOnly) return;
    if (cursor_ != anchor_) return insertText({}, c);
    const size_t other = previous ? gfx::prevGraphemeCluster(value, cursor_)
                                  : gfx::nextGraphemeCluster(value, cursor_);
    auto [start, end] = std::minmax(cursor_, other);
    eraseRange(start, end, anchor_, cursor_, c);
}

void LineEdit::eraseWord(bool previous, UiContext* c) {
    if (readOnly) return;
    if (cursor_ != anchor_) return insertText({}, c);
    const size_t other = previous ? prevWord(value, cursor_) : nextWord(value, cursor_);
    auto [start, end] = std::minmax(cursor_, other);
    eraseRange(start, end, anchor_, cursor_, c);
}

bool LineEdit::ctrlNavigate(const KeyEvent& e, UiContext& c) {
    const bool extend = e.mods & window::ModShift;
    size_t next = cursor_;
    switch (e.key) {
    case Key::Left:
        next = prevWord(value, cursor_);
        break;
    case Key::Right:
        next = nextWord(value, cursor_);
        break;
    case Key::Home:
        next = 0;
        break;
    case Key::End:
        next = value.size();
        break;
    default:
        return false;
    }
    breakCoalesce();
    selectWithAffinity(extend ? anchor_ : next, next, gfx::CaretAffinity::Downstream, &c);
    return true;
}

bool LineEdit::ctrlEdit(const KeyEvent& e, UiContext& c) {
    if (e.key == Key::Backspace) {
        eraseWord(true, &c);
        return true;
    }
    if (e.key == Key::Delete) {
        eraseWord(false, &c);
        return true;
    }
    return false;
}

bool LineEdit::ctrlClipboard(const KeyEvent& e, UiContext& c) {
    const auto action = clipboardCommandForKey(e.key, (e.mods & window::ModShift) != 0);
    const bool hasSelection = canCopySelection(passwordMode, anchor_, cursor_);
    if (action == ClipboardCommand::Copy) {
        if (hasSelection) c.copy(selectedText());
        return true;
    }
    if (action == ClipboardCommand::Cut) {
        if (writableClipboardSelection(readOnly, hasSelection)) {
            c.copy(selectedText());
            insertText({}, &c);
        }
        return true;
    }
    if (action == ClipboardCommand::Paste) {
        if (!readOnly) {
            if (auto clip = c.paste(); !clip.empty()) insertText(clip, &c);
        }
        return true;
    }
    return false;
}

bool LineEdit::ctrlHistory(const KeyEvent& e, UiContext& c) {
    if (readOnly && !passwordMode) return false;
    if (e.key == Key::Z) {
        if (e.mods & window::ModShift)
            redoWithContext(&c);
        else
            undoWithContext(&c);
        return true;
    }
    if (e.key == Key::Y) {
        redoWithContext(&c);
        return true;
    }
    return false;
}

bool LineEdit::command(const KeyEvent& e, UiContext& c) {
    if (ctrlNavigate(e, c) || ctrlEdit(e, c) || ctrlClipboard(e, c) || ctrlHistory(e, c)) return true;
    if (e.key == Key::A && !(e.mods & window::ModShift)) {
        breakCoalesce();
        selectWithAffinity(0, value.size(), gfx::CaretAffinity::Downstream, &c);
        return true;
    }
    return false;
}

int LineEdit::pageLines() const {
    const float h = textBounds().height;
    return std::max(1, static_cast<int>(std::floor(h / lineHeight)));
}

bool LineEdit::useWrap() const noexcept {
    return multiline_ && wordWrap && !passwordMode;
}

const gfx::FontCollection& LineEdit::textFonts(UiContext& c) const {
    return c.fontCollection(monospace);
}

void LineEdit::VisualLayout::append(std::vector<VisualLine>& out, std::string_view text,
                                    size_t first, size_t last, const gfx::FontCollection& fonts) const {
    const gfx::TextShapeParams params{.direction = key.direction};
    for (size_t logical = first; logical <= last;) {
        const size_t end = lineEnd(text, logical);
        if (!key.wrap || logical == end) {
            out.push_back({logical, logical, end, true});
        } else {
            const auto line = text.substr(logical, end - logical);
            const auto starts = gfx::detail::wrappedLineStarts(line, fonts, key.fontSize,
                                                               double(key.width) * key.scale,
                                                               params, key.scale);
            for (size_t i = 0; i < starts.size(); ++i) {
                const bool final = i + 1 == starts.size();
                out.push_back({logical, logical + starts[i], final ? end : logical + starts[i + 1], final});
            }
        }
        if (end == last) break;
        logical = end + 1;
    }
}

bool LineEdit::VisualLayout::materializeDirty(std::string_view text,
                                              const gfx::FontCollection& fonts) {
    std::vector<VisualLine> replacement;
    for (size_t i = 0; i < rows.size();) {
        if (rows[i].start != kDirtyRow) {
            ++i;
            continue;
        }
        const size_t first = rows[i].logicalStart;
        const size_t last = rows[i].end;
        if (first > last || last > text.size()) return false;
        replacement.clear();
        append(replacement, text, first, last, fonts);
        auto at = rows.erase(rows.begin() + std::ptrdiff_t(i));
        rows.insert(at, replacement.begin(), replacement.end());
        i += replacement.size();
    }
    return true;
}

bool LineEdit::VisualLayout::rewrap(std::string_view text, const gfx::FontCollection& fonts) {
    // Changes use successive document coordinates. Shift and merge dirty
    // paragraphs first, then wrap just those ranges against the final text.
    for (const auto& change : pending_) {
        if (!markDirty(rows, change.start, change.removed, change.added)) return false;
    }
    return materializeDirty(text, fonts);
}

void LineEdit::VisualLayout::update(Key next, std::string_view text,
                                    const gfx::FontCollection& fonts, bool matches) {
    const bool reuse = valid && matches && key == next;
    if (reuse && pending_.empty()) return;
    valid = false;
    const bool incremental = reuse && rewrap(text, fonts);
    if (!incremental) {
        key = next;
        rows.clear();
        append(rows, text, 0, text.size(), fonts);
        reflowed = true;
    }
    pending_.clear();
    valid = matches;
}

const gfx::ShapedRun* LineEdit::VisualLayout::findShape(const ShapeKey& shapeKey,
                                                        std::string_view line) noexcept {
    for (auto& entry : shapeCache) {
        if (!entry.valid || entry.key != shapeKey) continue;
        if (entry.text == line) {
            entry.used = true;
            return &entry.run;
        }
    }
    return nullptr;
}

LineEdit::VisualLayout::ShapeEntry& LineEdit::VisualLayout::evictShapeSlot() {
    if (shapeCache.size() < kShapeCacheCap) return shapeCache.emplace_back();
    while (shapeCache[shapeClock].used) {
        shapeCache[shapeClock].used = false;
        shapeClock = (shapeClock + 1) % kShapeCacheCap;
    }
    ShapeEntry& slot = shapeCache[shapeClock];
    shapeClock = (shapeClock + 1) % kShapeCacheCap;
    return slot;
}

std::span<const LineEdit::VisualLine> LineEdit::visualLinesReconciled(UiContext& c) const {
    if (!layout_) layout_ = std::make_unique<VisualLayout>();
    const auto& fonts = textFonts(c);
    const VisualLayout::Key key{std::max(1.f, textBounds().width), c.scale, typeSize(),
                                fonts.revision(), baseDirection, useWrap()};
    layout_->update(key, displayText(), fonts, true);
    return layout_->rows;
}

std::span<const LineEdit::VisualLine> LineEdit::visualLines(UiContext& c) const {
    if (!layout_) layout_ = std::make_unique<VisualLayout>();
    const auto& fonts = textFonts(c);
    const VisualLayout::Key key{std::max(1.f, textBounds().width), c.scale, typeSize(),
                                fonts.revision(), baseDirection, useWrap()};
    layout_->update(key, displayText(), fonts, buffer_.matches(value));
    return layout_->rows;
}

size_t LineEdit::visualLineIndex(std::span<const VisualLine> rows, size_t pos) const {
    // Every document has a row, even after a trailing newline.
    auto it = std::ranges::lower_bound(rows, pos, {}, &VisualLine::end);
    if (it == rows.end()) return rows.size() - 1;
    if (pos == it->end && !it->final && affinity_ == gfx::CaretAffinity::Downstream) ++it;
    return size_t(it - rows.begin());
}

std::pair<size_t, gfx::CaretAffinity> LineEdit::moveVisualVertical(int lineDelta, UiContext& c) const {
    const auto rows = visualLinesReconciled(c);
    const auto rowIndex = visualLineIndex(rows, cursor_);
    const auto target = static_cast<long long>(rowIndex) + lineDelta;
    if (target < 0) return {0, gfx::CaretAffinity::Downstream};
    if (target >= static_cast<long long>(rows.size())) return {value.size(), gfx::CaretAffinity::Upstream};
    const auto& source = rows[rowIndex];
    const float x = caretMetrics(source.start, source.end, c).x;
    const auto& row = rows[static_cast<size_t>(target)];
    return hitRangeStop(row.start, row.end, x, c);
}

std::pair<size_t, gfx::CaretAffinity> LineEdit::moveVertical(int lineDelta, UiContext& c) const {
    if (useWrap()) return moveVisualVertical(lineDelta, c);
    const auto start = lineStart(value, cursor_);
    const auto end = lineEnd(value, cursor_);
    if (lineDelta > 0 && end == value.size()) return {value.size(), gfx::CaretAffinity::Upstream};
    if (lineDelta < 0 && start == 0) return {0, gfx::CaretAffinity::Downstream};
    const float x = caretMetrics(start, end, c).x;
    const size_t dest = lineDelta > 0 ? stepLineDown(value, start, lineDelta)
                                      : stepLineUp(value, start, -lineDelta);
    return hitLineStop(dest, x, c);
}

bool LineEdit::verticalKey(const KeyEvent& e, UiContext& c) {
    if (!multiline_) return false;
    int delta = 0;
    if (e.key == Key::Up) delta = -1;
    else if (e.key == Key::Down) delta = 1;
    else if (e.key == Key::PageUp) delta = -pageLines();
    else if (e.key == Key::PageDown) delta = pageLines();
    else return false;
    breakCoalesce();
    const auto [next, affinity] = moveVertical(delta, c);
    selectWithAffinity((e.mods & window::ModShift) ? anchor_ : next, next, affinity, &c);
    return true;
}

std::pair<size_t, size_t> LineEdit::activeSlice(UiContext& c) const {
    if (!useWrap()) return {lineStart(value, cursor_), lineEnd(value, cursor_)};
    const auto rows = visualLinesReconciled(c);
    const auto& row = rows[visualLineIndex(rows, cursor_)];
    return {row.start, row.end};
}

size_t LineEdit::stepVisualHorizontal(int visualDelta, UiContext& c,
                                      gfx::CaretAffinity& outAffinity) const {
    const auto [sliceStart, sliceEnd] = activeSlice(c);
    const auto line = std::string_view(value).substr(sliceStart, sliceEnd - sliceStart);
    size_t glyphBytes = 1;
    const auto& run = shapeLineCached(line, c, glyphBytes);
    outAffinity = affinity_;
    const size_t nextDisp = run.visualStepCaret(
        toDisplayOffset(line, cursor_ - sliceStart, glyphBytes), visualDelta, &outAffinity);
    const size_t next = sliceStart + fromDisplayOffset(line, nextDisp, glyphBytes);
    if (next != cursor_ || outAffinity != affinity_ || !multiline_) return next;
    const bool back = run.isRtl() == (visualDelta > 0);
    if (!useWrap()) return crossNewline(value, sliceStart, sliceEnd, cursor_, back, outAffinity);
    const auto& rows = layout_->rows;
    const auto* row = adjacentRow(rows, visualLineIndex(rows, cursor_), back);
    if (!row) return cursor_;
    const auto adjacent = std::string_view(value).substr(row->start, row->end - row->start);
    const auto& target = shapeLineCached(adjacent, c, glyphBytes);
    return enterRow(*row, target, cursor_, back, outAffinity);
}

size_t LineEdit::collapseVisualSelection(int visualDelta, UiContext& c,
                                         gfx::CaretAffinity& outAffinity) const {
    const auto [sliceStart, sliceEnd] = activeSlice(c);
    const auto line = std::string_view(value).substr(sliceStart, sliceEnd - sliceStart);
    size_t glyphBytes = 1;
    const auto& run = shapeLineCached(line, c, glyphBytes);
    const bool back = run.isRtl() == (visualDelta > 0);
    outAffinity = back ? gfx::CaretAffinity::Downstream : gfx::CaretAffinity::Upstream;
    if (anchor_ < sliceStart || anchor_ > sliceEnd) {
        return back ? std::min(anchor_, cursor_) : std::max(anchor_, cursor_);
    }
    const int64_t xA = run.caretX26_6(toDisplayOffset(line, anchor_ - sliceStart, glyphBytes));
    const int64_t xC = run.caretX26_6(toDisplayOffset(line, cursor_ - sliceStart, glyphBytes),
                                      affinity_);
    if (xA == xC) return back ? std::min(anchor_, cursor_) : std::max(anchor_, cursor_);
    return (visualDelta < 0) == (xA < xC) ? anchor_ : cursor_;
}

size_t LineEdit::lineBoundary(bool home, UiContext& c) const {
    const auto [start, end] = activeSlice(c);
    return home ? start : end;
}

bool LineEdit::navigate(const KeyEvent& e, UiContext& c) {
    const bool extend = (e.mods & window::ModShift) != 0;
    const bool collapse = !extend && anchor_ != cursor_;
    gfx::CaretAffinity nextAff = gfx::CaretAffinity::Downstream;
    size_t next = cursor_;
    if (e.key == Key::Left || e.key == Key::Right) {
        const int delta = (e.key == Key::Left) ? -1 : 1;
        next = collapse ? collapseVisualSelection(delta, c, nextAff)
                        : stepVisualHorizontal(delta, c, nextAff);
    } else if (e.key == Key::Home || e.key == Key::End) {
        next = lineBoundary(e.key == Key::Home, c);
        nextAff = e.key == Key::Home ? gfx::CaretAffinity::Downstream : gfx::CaretAffinity::Upstream;
    } else {
        return false;
    }
    breakCoalesce();
    selectWithAffinity(extend ? anchor_ : next, next, nextAff, &c);
    return true;
}

bool LineEdit::onKey(const KeyEvent& e, UiContext& c) {
    reconcileValue();
    // Native IMEs report the result separately. Candidate keys must not reach
    // an enclosing dialog, command palette, or accelerator.
    if (!preedit_.empty()) {
        if (e.key == Key::Escape) {
            ++textRevision_;
            clearPreview();
            syncIme(&c);
        }
        return true;
    }
    const bool altGr = (e.mods & window::ModCtrl) && (e.mods & window::ModAlt);
    if (!altGr && (e.mods & (window::ModCtrl | window::ModSuper))) return command(e, c);
    return navigate(e, c) || verticalKey(e, c) || editKey(e, c);
}

bool LineEdit::editKey(const KeyEvent& e, UiContext& c) {
    switch (e.key) {
    case Key::Return:
        if (multiline_)
            insertText("\n", &c);
        else
            enterPressed.emit();
        return true;
    case Key::Escape:
        escapePressed.emit();
        return true;
    case Key::Backspace:
        erase(true, &c);
        return true;
    case Key::Delete:
        erase(false, &c);
        return true;
    default:
        if (e.text.empty()) return false;
        insertText(e.text, &c);
        return true;
    }
}

void LineEdit::clearPreview(bool beforeCommit) {
    if (layout_) {
        if (!beforeCommit) layout_->isolateCommit = false;
        if (layout_->preview) {
            layout_->preview.reset();
            layout_->pending_.clear();
            layout_->valid = false;
            reveal_ = true;
        }
    }
    preedit_.clear();
    preeditCursor_ = 0;
    previewRange_ = {};
    hidePreviewCursor_ = false;
}

std::string_view LineEdit::displayText() const {
    if (layout_ && layout_->preview) return *layout_->preview;
    return value;
}

size_t LineEdit::displayCursor() const {
    if (preedit_.empty()) return cursor_;
    return previewRange_.start + preeditCursor_;
}

size_t LineEdit::documentOffset(size_t pos) const {
    if (preedit_.empty()) return pos;
    const auto [first, last] = previewRange_;
    if (pos <= first) return pos;
    if (pos < first + preedit_.size()) return first;
    return pos - preedit_.size() + (last - first);
}

TextInputDocument LineEdit::textInputDocument() const {
    return {value, anchor_, cursor_, textRevision_, readOnly, multiline_};
}

bool LineEdit::setTextInputSelection(std::size_t anchor, std::size_t cursor) {
    if (boundary(value, anchor) != anchor || boundary(value, cursor) != cursor) return false;
    select(anchor, cursor);
    return true;
}

bool LineEdit::commitTextInput(const window::TextInputEdit& edit, window::TextInputRange& range, UiContext& ctx) {
    const auto input = edit.preserveSelection ? selectedText() : normalize(*edit.commit, multiline_);
    const auto length = range.end - range.start;
    const auto end = range.start + input.size();
    Edit entry{range.start, anchor_, cursor_, value.substr(range.start, length), input};
    entry.keepSelection = edit.preserveSelection;
    pushUndo(std::move(entry));
    const auto first = std::min(anchor_, cursor_);
    auto anchor = edit.preserveSelection ? range.start + (anchor_ - first) : end;
    auto cursor = edit.preserveSelection ? range.start + (cursor_ - first) : end;
    const auto expected = textRevision_ + 1;
    WeakRef<LineEdit> self(*this);
    apply(range.start, length, input, anchor, cursor, &ctx);
    range = {std::min(anchor, cursor), std::max(anchor, cursor)};
    return self.alive() && textRevision_ == expected && states.focused;
}

bool LineEdit::applyTextInput(const window::TextInputEdit& edit, UiContext& ctx) {
    return detail::EditorInput::dispatch(*this, edit, ctx);
}

bool LineEdit::applyNativeEdit(const window::TextInputEdit& edit, UiContext& ctx) {
    if (!detail::EditorInput::current(*this, edit.target, textInputDocument(), ctx)) return false;
    const window::TextInputRange selected{std::min(anchor_, cursor_), std::max(anchor_, cursor_)};
    auto range = edit.replacement.value_or(preedit_.empty() ? selected : previewRange_);
    if (range.start > range.end || range.end > value.size()) return false;
    if (edit.changesDocument()) {
        if (!commitTextInput(edit, range, ctx)) return true;
    }
    if (edit.preedit && !passwordMode)
        updatePreview(*edit.preedit, range, edit.hideCursor);
    else
        clearPreview(!edit.changesDocument());
    syncIme(&ctx);
    return true;
}

bool LineEdit::onText(const window::TextInputEvent& e, UiContext& c) {
    reconcileValue();
    if (auto edit = detail::EditorInput::take(*this, e, c)) return applyNativeEdit(*edit, c);
    // An empty platform result isn't the explicit "delete selection" command.
    if (readOnly || e.text.empty()) {
        clearPreview();
        syncIme(&c);
        return true;
    }
    insertText(e.text, &c);
    return true;
}

bool LineEdit::onPreedit(const window::ImePreeditEvent& e, UiContext& c) {
    reconcileValue();
    if (auto edit = detail::EditorInput::take(*this, e, c)) return applyNativeEdit(*edit, c);
    if (readOnly || passwordMode) {
        clearPreview();
        if (passwordMode) clearHistory();
        return false;
    }
    updatePreview(e, {std::min(anchor_, cursor_), std::max(anchor_, cursor_)}, false);
    syncIme(&c);
    return true;
}

void LineEdit::updatePreview(const window::ImePreeditEvent& e, window::TextInputRange range, bool hideCursor) {
    // Cocoa can unmark just before delivering the commit. Keep the undo
    // boundary across an empty preview, without recording or undoing an edit.
    clearPreview(true);
    if (!e.text.empty()) {
        if (!layout_) layout_ = std::make_unique<VisualLayout>();
        const auto [first, last] = range;
        previewRange_ = range;
        hidePreviewCursor_ = hideCursor;
        preedit_ = normalize(e.text, multiline_);
        const auto end = boundary(e.text, e.cursorEnd);
        preeditCursor_ = normalize(std::string_view(e.text).substr(0, end), multiline_).size();
        layout_->preview.emplace(value).replace(first, last - first, preedit_);
        layout_->isolateCommit = true;
        layout_->pending_.clear();
        layout_->valid = false;
        reveal_ = true;
    }
}

void LineEdit::onFocus(bool focused) {
    reconcileValue();
    clearPreview();
    breakCoalesce();
    reveal_ = focused;
    if (focused) syncIme(contextPtr());
}

bool LineEdit::showFocusRing(const UiContext& c) const {
    return !readOnly || c.focusVisible();
}

void LineEdit::setLeadingMask(std::string baseKey, IconMask::Provider provider) {
    leading_.setProvider(std::move(baseKey), std::move(provider));
    reveal_ = true;
}

bool LineEdit::hasClear() const {
    return clearable && !readOnly && !multiline_ && !value.empty();
}

RectF LineEdit::clearBounds() const {
    if (!dense()) return {bounds.right() - 30, bounds.y + (bounds.height - 26) / 2, 26, 26};
    const float size = std::min(21.f, bounds.height);
    return {bounds.right() - size - 4, bounds.y + (bounds.height - size) / 2, size, size};
}

RectF LineEdit::textBounds() const {
    auto b = dense() ? inset(bounds, 4, 2) : inset(bounds, 8, 6);
    if (dense() && !multiline_ && b.height > lineHeight) b.y += (b.height - lineHeight) / 2;
    if (multiline_ && compactMetrics()) b.width -= detail::VerticalBar::gutter;
    if (!multiline_ && leading_) {
        b.x += 26;
        b.width -= 26;
    }
    if (hasClear()) b.width -= 26;
    b.width = std::max(0.f, b.width);
    return b;
}

window::CursorShape LineEdit::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    return hovered && overClear_ && hasClear() ? window::CursorShape::Pointer : window::CursorShape::Text;
}

size_t LineEdit::toDisplayOffset(std::string_view line, size_t relByte, size_t glyphBytes) const {
    return passwordMode ? graphemeCount(line, relByte) * glyphBytes : relByte;
}

size_t LineEdit::fromDisplayOffset(std::string_view line, size_t dispByte, size_t glyphBytes) const {
    if (!passwordMode) return std::min(dispByte, line.size());
    return byteAtGrapheme(line, glyphBytes ? dispByte / glyphBytes : 0);
}

const gfx::ShapedRun& LineEdit::shapeLineCached(std::string_view line, UiContext& c,
                                                size_t& glyphBytes) const {
    if (!layout_) layout_ = std::make_unique<VisualLayout>();
    const auto& fonts = textFonts(c);
    const float fontSize = typeSize();
    gfx::TextShapeParams params;
    params.direction = baseDirection;
    if (passwordMode) {
        layout_->shapeCache.clear();
        layout_->shapeClock = 0;
        const auto glyph = maskGlyph(fonts);
        glyphBytes = glyph.size();
        layout_->scratchRun = gfx::TextLayout::shape(maskString(line, glyph), fonts,
                                                     fontSize, params, c.scale);
        return layout_->scratchRun;
    }
    glyphBytes = 1;
    if (line.size() > VisualLayout::kMaxCachedLineBytes) {
        layout_->scratchRun = gfx::TextLayout::shape(line, fonts, fontSize, params, c.scale);
        return layout_->scratchRun;
    }
    const VisualLayout::ShapeKey key{
        hashBytes64(line), line.size(), fonts.revision(),
        std::bit_cast<uint32_t>(fontSize), std::bit_cast<uint32_t>(c.scale),
        baseDirection, monospace, false};
    if (const auto* hit = layout_->findShape(key, line)) return *hit;
    auto run = gfx::TextLayout::shape(line, fonts, fontSize, params, c.scale);
    auto& slot = layout_->evictShapeSlot();
    slot.key = key;
    slot.text.assign(line);
    slot.run = std::move(run);
    slot.valid = true;
    slot.used = true;
    return slot.run;
}

float LineEdit::lineAlignOffset(const gfx::ShapedRun& run, float availWidth,
                                float scale) const noexcept {
    if (!run.isRtl() || !(scale > 0.f)) return 0.f;
    const float runW = float(run.width() / scale);
    return std::max(0.f, availWidth - runW);
}

std::pair<size_t, gfx::CaretAffinity> LineEdit::hitRangeStop(size_t start, size_t end, float x,
                                                               UiContext& c) const {
    const auto line = displayText().substr(start, end - start);
    size_t glyphBytes = 1;
    const auto& run = shapeLineCached(line, c, glyphBytes);
    const float align = lineAlignOffset(run, textBounds().width, c.scale);
    const auto stop = run.hitTestStop(double(x - align) * c.scale);
    return {documentOffset(start + fromDisplayOffset(line, stop.byte, glyphBytes)), stop.affinity};
}

std::pair<size_t, gfx::CaretAffinity> LineEdit::hitLineStop(size_t start, float x,
                                                            UiContext& c) const {
    return hitRangeStop(start, lineEnd(value, start), x, c);
}

LineEdit::CaretMetrics LineEdit::caretMetrics(size_t start, size_t end, UiContext& c) const {
    const auto line = displayText().substr(start, end - start);
    const size_t rel = std::clamp(displayCursor(), start, end) - start;
    size_t glyphBytes = 1;
    const auto& run = shapeLineCached(line, c, glyphBytes);
    const size_t disp = toDisplayOffset(line, rel, glyphBytes);
    const float align = lineAlignOffset(run, textBounds().width, c.scale);
    return {align + caretX(run, disp, c.scale, affinity_), float(run.width() / c.scale)};
}

std::pair<size_t, gfx::CaretAffinity> LineEdit::hitStop(float x, float y, UiContext& c) const {
    const auto b = textBounds();
    const auto rows = visualLinesReconciled(c);
    const double dy = std::max(0.f, y - b.y + scrollY_);
    const auto index = size_t(std::min(dy / lineHeight, double(rows.size() - 1)));
    const auto& row = rows[index];
    return hitRangeStop(row.start, row.end, x - b.x + scrollX_, c);
}

void LineEdit::selectAtPointer(const PointerButtonEvent& e, UiContext& c) {
    breakCoalesce();
    const auto [at, aff] = hitStop(e.x, e.y, c);
    dragSelect_ = e.clickCount <= 1;
    if (e.clickCount >= 3) {
        selectWithAffinity(lineStart(value, at), lineEnd(value, at),
                           gfx::CaretAffinity::Downstream, &c);
    } else if (e.clickCount == 2) {
        auto [a, b] = wordRange(value, at);
        selectWithAffinity(a, b, gfx::CaretAffinity::Downstream, &c);
    } else {
        selectWithAffinity((e.mods & window::ModShift) ? anchor_ : at, at, aff, &c);
    }
}

bool LineEdit::onPointer(const PointerButtonEvent& e, UiContext& c) {
    reconcileValue();
    if (e.button != MouseButton::Left) return false;
    states.pressed = e.pressed;
    if (scrollPointer(e)) return true;
    overClear_ = hovered && contains(clearBounds(), e.x, e.y);
    if (!e.pressed) {
        dragSelect_ = false;
        if (std::exchange(clearPressed_, false) && overClear_ && hasClear()) {
            selectWithAffinity(0, value.size(), gfx::CaretAffinity::Downstream, &c);
            insertText({}, &c);
        }
        return true;
    }
    clearPressed_ = overClear_ && hasClear();
    if (!clearPressed_) selectAtPointer(e, c);
    return true;
}

bool LineEdit::onMove(const PointerMoveEvent& e, UiContext& c) {
    reconcileValue();
    if (scrollGrab_ >= 0) {
        scrollFromPointer(e.y);
        return true;
    }
    const bool over = hovered && contains(clearBounds(), e.x, e.y);
    const bool changedHover = std::exchange(overClear_, over) != over;
    if (!states.pressed || clearPressed_ || !dragSelect_) return changedHover && hasClear();
    const auto [at, aff] = hitStop(e.x, e.y, c);
    selectWithAffinity(anchor_, at, aff, &c);
    return true;
}

bool LineEdit::scrollPointer(const PointerButtonEvent& e) {
    if (!multiline_ || !compactMetrics()) return false;
    const detail::VerticalBar bar(inset(bounds, 1, 1), maxScroll(), scrollY_);
    if (!bar.pointer(e, scrollGrab_)) return false;
    if (e.pressed) scrollFromPointer(e.y);
    return true;
}

void LineEdit::scrollFromPointer(float y) {
    const detail::VerticalBar bar(inset(bounds, 1, 1), maxScroll(), scrollY_);
    scrollY_ = bar.offsetAt(y, scrollGrab_);
    reveal_ = false;
    if (layout_) layout_->userScrolled = true;
}

void LineEdit::onCancel() {
    scrollGrab_ = -1;
    Widget::onCancel();
    clearPressed_ = overClear_ = dragSelect_ = false;
}

float LineEdit::contentHeight(UiContext& c) const {
    return float(visualLines(c).size()) * lineHeight + (dense() ? 4.f : 12.f);
}

float LineEdit::maxScroll(size_t rowCount) const {
    return std::max(0.f, float(rowCount) * lineHeight - textBounds().height);
}

float LineEdit::maxScroll() const {
    if (auto* c = contextPtr()) return maxScroll(visualLines(*c).size());
    return maxScroll(1 + std::count(value.begin(), value.end(), '\n'));
}

bool LineEdit::canConsumeScroll(float dx, float dy) const {
    (void)dx;
    if (!multiline_) return false;
    if (dy > 0.f) return scrollY_ < maxScroll();
    if (dy < 0.f) return scrollY_ > 0.f;
    return false;
}

bool LineEdit::onScroll(const ScrollEvent& e, UiContext&) {
    if (!multiline_ || !std::isfinite(e.deltaY)) return false;
    const float next = std::clamp(scrollY_ + e.deltaY, 0.f, maxScroll());
    if (next == scrollY_) return false;
    scrollY_ = next;
    reveal_ = false;
    if (layout_) layout_->userScrolled = true;
    return true;
}

void LineEdit::syncIme(UiContext* c) {
    if (!states.focused || !c || !c->window) return;
    WeakRef<LineEdit> self(*this);
    c->window->textInputChanged();
    if (!self.alive() || !states.focused || bounds.empty()) return;
    updateViewport(*c, textBounds(), visualLinesReconciled(*c), true);
}

GlyphSelection LineEdit::paintSelection(Painter& p, UiContext& c, RectF box, float lineOriginX,
                                        const gfx::ShapedRun& run, size_t start,
                                        std::string_view line, size_t glyphBytes) {
    const size_t end = start + line.size();
    auto [a, b] = std::minmax(cursor_, anchor_);
    if (!preedit_.empty() || a >= b || a > end || b <= start) return {};
    const size_t dispA = toDisplayOffset(line, std::max(a, start) - start, glyphBytes);
    const size_t dispB = toDisplayOffset(line, std::min(b, end) - start, glyphBytes);
    for (const auto& rect : run.selectionRects(dispA, dispB)) {
        const float left = lineOriginX + float(rect.x0 / c.scale);
        const float right = lineOriginX + float(rect.x1 / c.scale);
        c.fill(p, {left, box.y, std::max(0.f, right - left), box.height}, c.theme.selection);
    }
    if (b > end) {
        const float runEnd = lineOriginX + float(run.width() / c.scale);
        if (runEnd < box.right()) {
            c.fill(p, {runEnd, box.y, box.right() - runEnd, box.height}, c.theme.selection);
        }
    }
    return {dispA, dispB, c.theme.onSelection};
}

void LineEdit::paintCaret(Painter& p, UiContext& c, RectF box, float lineOriginX,
                          const gfx::ShapedRun& run, size_t relCursor, std::string_view line,
                          size_t glyphBytes) {
    const size_t dispCur = toDisplayOffset(line, relCursor, glyphBytes);
    const float maxX = std::max(box.x, box.right() - 1.f);
    const float cx = std::min(maxX, lineOriginX + caretX(run, dispCur, c.scale, affinity_));
    c.fill(p, {cx, box.y + 2, 1, lineHeight - 4}, c.theme.text);
    const float upX = lineOriginX + caretX(run, dispCur, c.scale, gfx::CaretAffinity::Upstream);
    const float dnX = lineOriginX + caretX(run, dispCur, c.scale, gfx::CaretAffinity::Downstream);
    if (std::abs(upX - dnX) > 0.5f) {
        const float secX = std::min(maxX, affinity_ == gfx::CaretAffinity::Upstream ? dnX : upX);
        c.fill(p, {secX, box.y + 2, 1, 5}, c.theme.accent);
    }
}

void LineEdit::underlinePreview(Painter& p, UiContext& c, RectF box, float x,
                                const gfx::ShapedRun& run, const VisualLine& row) {
    const auto first = previewRange_.start;
    const auto a = std::max(first, row.start);
    const auto b = std::min(first + preedit_.size(), row.end);
    if (b <= a) return;
    for (const auto& rect : run.selectionRects(a - row.start, b - row.start)) {
        const float x0 = x + float(rect.x0 / c.scale);
        const float x1 = x + float(rect.x1 / c.scale);
        c.fill(p, {x0, box.bottom() - 1, std::max(0.f, x1 - x0), 1}, c.theme.accent);
    }
}

void LineEdit::paintLine(Painter& p, UiContext& c, RectF box, const VisualLine& row, bool hasCaret) {
    const size_t start = row.start;
    const auto line = displayText().substr(start, row.end - start);
    const size_t relCursor = hasCaret ? std::clamp(displayCursor(), start, row.end) - start : 0;
    size_t glyphBytes = 1;
    const auto& run = shapeLineCached(line, c, glyphBytes);
    const float align = lineAlignOffset(run, textBounds().width, c.scale);
    const float lineOriginX = box.x + align;
    auto selection = paintSelection(p, c, box, lineOriginX, run, start, line, glyphBytes);
    const float px = typeSize() * c.scale;
    const float baseline = detail::centeredBaseline(c.physical(box), textFonts(c).primary().metrics(), px);
    c.glyphs.draw(p, run, lineOriginX * c.scale, baseline, px, c.theme.text, monospace, selection);
    if (!preedit_.empty()) underlinePreview(p, c, box, lineOriginX, run, row);
    if (hasCaret && !hidePreviewCursor_) paintCaret(p, c, box, lineOriginX, run, relCursor, line, glyphBytes);
}

void LineEdit::paintPlaceholder(Painter& p, UiContext& c, RectF box) {
    if (placeholder.empty()) return;
    gfx::TextShapeParams params;
    params.direction = baseDirection;
    const auto& fonts = textFonts(c);
    const auto run = gfx::TextLayout::shape(placeholder, fonts, typeSize(), params, c.scale);
    const float align = lineAlignOffset(run, box.width, c.scale);
    const float px = typeSize() * c.scale;
    const float baseline = detail::centeredBaseline(c.physical(box), fonts.primary().metrics(), px);
    c.glyphs.draw(p, run, (box.x + align) * c.scale, baseline, px, c.theme.textMuted, monospace);
}

void LineEdit::paintChrome(Painter& p, UiContext& c) {
    const float radius = c.fieldRadius(5.f, bounds.height);
    const auto& t = c.theme;
    if (dense()) {
        const auto edge = states.focused ? t.focusRing : (hovered ? t.borderStrong : t.border);
        c.surface(p, bounds, t.surface, radius, edge);
        return;
    }
    if (!states.focused || focusVisual != FocusVisual::Custom || !showFocusRing(c)) {
        c.surface(p, bounds, t.surfaceSunken, radius, hovered ? t.borderStrong : t.border);
        return;
    }
    const Color edge = ensureContrast(t.accent, t.surfaceSunken, 3.0);
    c.surface(p, bounds, t.surfaceSunken, radius, edge, 1.5f);
    if (!readOnly && radius <= 8.f)
        c.fill(p, {bounds.x + 5, bounds.bottom() - 2, std::max(0.f, bounds.width - 10.f), 2}, edge, c.controlRadius(1.f));
}

void LineEdit::paintIcons(Painter& p, UiContext& c) {
    auto& t = c.theme;
    if (multiline_) return;
    if (leading_)
        leading_.draw(p, c, {bounds.x + 8, bounds.y + (bounds.height - 18) / 2, 18, 18}, t.textSecondary);
    if (!hasClear()) return;
    const auto button = clearBounds();
    const bool hot = hovered && overClear_;
    if (hot) c.fill(p, inset(button, 2, 2), clearPressed_ ? t.surfacePressed : t.surfaceHover,
                    c.itemRadius(std::min(11.f, button.width * 0.5f)));
    const auto r = c.physical(inset(button, dense() ? 7.f : 9.f, dense() ? 7.f : 9.f));
    const auto color = c.rgba(hot ? t.text : t.textSecondary);
    p.drawCapsule({r.x, r.y}, {r.right(), r.bottom()}, c.scale, color);
    p.drawCapsule({r.right(), r.y}, {r.x, r.bottom()}, c.scale, color);
}

void LineEdit::paint(Painter& p, UiContext& c) {
    reconcileValue();
    if (passwordMode || readOnly) clearPreview();
    paintChrome(p, c);
    paintIcons(p, c);
    const auto b = textBounds();
    const auto rows = visualLinesReconciled(c);
    const size_t caretRow = updateViewport(c, b, rows, false);
    p.pushClip(c.physical(b));
    if (value.empty() && preedit_.empty()) paintPlaceholder(p, c, {b.x, b.y, b.width, lineHeight});
    const size_t first = size_t(scrollY_ / lineHeight);
    float y = b.y + float(first) * lineHeight - scrollY_;
    for (size_t i = first; i < rows.size() && y < b.bottom(); ++i) {
        paintLine(p, c, {b.x - scrollX_, y, b.width + scrollX_, lineHeight}, rows[i], i == caretRow);
        y += lineHeight;
    }
    p.popClip();
    if (multiline_ && c.compactMetrics()) {
        const detail::VerticalBar bar(inset(bounds, 1, 1), maxScroll(rows.size()), scrollY_);
        bar.paint(p, c, scrollGrab_ >= 0);
    }
}

size_t LineEdit::updateViewport(UiContext& c, RectF b, std::span<const VisualLine> rows, bool syncIme) {
    if (layout_->reflowed || layout_->height != b.height) {
        layout_->reflowed = false;
        layout_->height = b.height;
        scrollX_ = 0.f;
        if (states.focused && !layout_->userScrolled) reveal_ = true;
    }
    scrollY_ = std::clamp(scrollY_, 0.f, maxScroll(rows.size()));
    if (!states.focused) return std::string::npos;
    const size_t index = visualLineIndex(rows, displayCursor());
    if (reveal_ || syncIme) positionCaret(c, b, index, rows[index]);
    return index;
}

void LineEdit::positionCaret(UiContext& c, RectF b, size_t rowIndex, const VisualLine& row) {
    const float y = lineHeight * float(rowIndex);
    const auto [x, runWidth] = caretMetrics(row.start, row.end, c);
    if (reveal_) {
        const float maxScrollX = std::max(0.f, runWidth + 2.f - b.width);
        scrollX_ = std::clamp(std::max(x + 2.f - b.width, std::min(x, scrollX_)), 0.f, maxScrollX);
        scrollY_ = std::clamp(std::max(y + lineHeight - b.height, std::min(y, scrollY_)),
                              0.f, maxScroll(layout_->rows.size()));
        reveal_ = false;
        layout_->userScrolled = false;
    }
    if (c.window)
        c.window->setImeCursorRect({b.x - scrollX_ + x, b.y - scrollY_ + y + 2.f, 1.f, lineHeight - 4.f});
}
} // namespace nuski::ui
