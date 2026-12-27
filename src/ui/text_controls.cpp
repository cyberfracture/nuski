// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/text_controls.h>

#include "../gfx/text_wrap.h"
#include "editor_input.h"
#include "text_metrics.h"
#include "vertical_bar.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace nuski::ui {
namespace {
constexpr float lineHeight = 21;
constexpr Clock::Time kUndoCoalesceWindow{500};
constexpr std::size_t kMaxUndoBytes = 4u * 1024u * 1024u;

template <class EditVec>
std::size_t undoBufferBytes(const EditVec& edits) noexcept {
    std::size_t total = 0;
    for (const auto& e : edits) total += e.removed.size() + e.added.size();
    return total;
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
    return text.size() == size() &&
           std::equal(bytes_.begin(), bytes_.begin() + start_, text.begin()) &&
           std::equal(bytes_.begin() + end_, bytes_.end(), text.begin() + start_);
}

// The layout normally caches only offsets. During composition it also owns a
// temporary view of the replacement. The gap buffer and Widget::value stay committed.
struct LineEdit::VisualLayout {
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
    Key key{};
    std::optional<Change> pending;
    std::optional<std::string> preview;
    bool isolateCommit{};
    std::vector<VisualLine> rows;
    float height{};
    bool valid{}, reflowed{}, userScrolled{};

    void append(std::vector<VisualLine>& out, std::string_view text, size_t first,
                size_t last, const gfx::FontCollection& fonts) const;
    void rewrap(std::string_view text, const gfx::FontCollection& fonts, Change change);
    void update(Key next, std::string_view text, const gfx::FontCollection& fonts, bool matches);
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

void LineEdit::setText(std::string text) {
    undo_.clear();
    redo_.clear();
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
    undo_.clear();
    redo_.clear();
    clearPreview();
    layout_.reset();
    anchor_ = boundary(value, anchor_);
    cursor_ = boundary(value, cursor_);
    affinity_ = gfx::CaretAffinity::Downstream;
    reveal_ = true;
}

void LineEdit::selectWithAffinity(size_t anchor, size_t cursor, gfx::CaretAffinity affinity) {
    reconcileValue();
    ++textRevision_;
    cursor_ = boundary(value, cursor);
    anchor_ = boundary(value, anchor);
    affinity_ = affinity;
    clearPreview();
    reveal_ = true;
    syncIme(contextPtr());
}

void LineEdit::select(size_t anchor, size_t cursor) {
    selectWithAffinity(anchor, cursor, gfx::CaretAffinity::Downstream);
}

std::string LineEdit::selectedText() const {
    const auto [a, b] = std::minmax(cursor_, anchor_);
    return a < value.size() ? value.substr(a, b - a) : std::string{};
}

void LineEdit::pushUndo(Edit edit) {
    if (passwordMode) {
        undo_.clear();
        redo_.clear();
        return;
    }
    redo_.clear();
    const std::size_t entryBytes = edit.removed.size() + edit.added.size();
    if (entryBytes > kMaxUndoBytes) {
        undo_.clear();
        return;
    }
    std::size_t totalBytes = undoBufferBytes(undo_) + entryBytes;
    while (!undo_.empty() && (undo_.size() >= 256 || totalBytes > kMaxUndoBytes)) {
        totalBytes -= undo_.front().removed.size() + undo_.front().added.size();
        undo_.erase(undo_.begin());
    }
    undo_.push_back(std::move(edit));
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
    if (!coalesceWithinCapacity(undoBufferBytes(undo_), input.size(), kMaxUndoBytes)) return false;
    return last.start + last.added.size() == start && withinCoalesceWindow(last.time, c->loop->now());
}

void LineEdit::apply(size_t start, size_t count, std::string_view input, size_t anchor, size_t cursor,
                     UiContext* c) {
    ++textRevision_;
    if (passwordMode) {
        undo_.clear();
        redo_.clear();
    }
    buffer_.replace(start, count, input);
    if (layout_) {
        // Multiple edits between layouts may overlap. Rebuild once on demand.
        if (layout_->pending) layout_->valid = false;
        layout_->pending = VisualLayout::Change{start, count, input.size()};
    }
    value = buffer_.str();
    cursor_ = boundary(value, cursor);
    anchor_ = boundary(value, anchor);
    affinity_ = gfx::CaretAffinity::Downstream;
    clearPreview();
    reveal_ = true;
    WeakRef<LineEdit> self(*this);
    changed.emit(value);
    if (!self.alive()) return;
    syncIme(c ? c : contextPtr());
}

void LineEdit::insert(std::string_view text) {
    insertText(text, contextPtr());
}

void LineEdit::insertText(std::string_view text, UiContext* c) {
    if (readOnly) return;
    reconcileValue();
    const auto input = normalize(text, multiline_);
    const size_t start = std::min(cursor_, anchor_);
    if (input.empty() && anchor_ == cursor_) return;
    const bool isolated = layout_ && layout_->isolateCommit;
    if (!isolated && canCoalesce(start, input, c)) {
        auto& last = undo_.back();
        last.added.append(input);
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

void LineEdit::undo() {
    reconcileValue();
    if (passwordMode) {
        undo_.clear();
        redo_.clear();
        return;
    }
    if (readOnly || undo_.empty()) return;
    redo_.push_back(std::move(undo_.back()));
    undo_.pop_back();
    auto& e = redo_.back();
    apply(e.start, e.added.size(), e.removed, e.anchor, e.cursor, contextPtr());
}

void LineEdit::redo() {
    reconcileValue();
    if (passwordMode) {
        undo_.clear();
        redo_.clear();
        return;
    }
    if (readOnly || redo_.empty()) return;
    undo_.push_back(std::move(redo_.back()));
    redo_.pop_back();
    auto& e = undo_.back();
    e.coalesceable = false;
    const auto end = e.start + e.added.size();
    auto first = std::min(e.anchor, e.cursor);
    auto anchor = e.keepSelection ? e.start + (e.anchor - first) : end;
    auto cursor = e.keepSelection ? e.start + (e.cursor - first) : end;
    apply(e.start, e.removed.size(), e.added, anchor, cursor, contextPtr());
}

void LineEdit::eraseRange(size_t start, size_t end, size_t oldAnchor, size_t oldCursor, UiContext* c) {
    if (readOnly || start >= end) return;
    std::string removed = value.substr(start, end - start);
    pushUndo({start, oldAnchor, oldCursor, removed, {}, {}, false, false});
    apply(start, removed.size(), {}, start, start, c);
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

bool LineEdit::ctrlNavigate(const KeyEvent& e) {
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
    select(extend ? anchor_ : next, next);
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

bool LineEdit::ctrlHistory(const KeyEvent& e) {
    if (readOnly && !passwordMode) return false;
    if (e.key == Key::Z) {
        if (e.mods & window::ModShift)
            redo();
        else
            undo();
        return true;
    }
    if (e.key == Key::Y) {
        redo();
        return true;
    }
    return false;
}

bool LineEdit::command(const KeyEvent& e, UiContext& c) {
    if (ctrlNavigate(e) || ctrlEdit(e, c) || ctrlClipboard(e, c) || ctrlHistory(e)) return true;
    if (e.key == Key::A && !(e.mods & window::ModShift)) {
        breakCoalesce();
        select(0, value.size());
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

void LineEdit::VisualLayout::rewrap(std::string_view text, const gfx::FontCollection& fonts,
                                    Change change) {
    // An edit can split or join paragraphs. Only the logical lines touching
    // the edit need shaping. The unchanged suffix needs a byte offset shift.
    const size_t first = lineStart(text, change.start);
    const size_t last = lineEnd(text, change.start + change.added);
    const size_t oldLast = last - change.added + change.removed;
    const auto begin = std::ranges::lower_bound(rows, first, {}, &VisualLine::logicalStart);
    const auto end = std::ranges::upper_bound(rows, oldLast, {}, &VisualLine::logicalStart);
    std::vector<VisualLine> replacement;
    append(replacement, text, first, last, fonts);
    if (change.added != change.removed) {
        for (auto it = end; it != rows.end(); ++it) {
            it->logicalStart = it->logicalStart - change.removed + change.added;
            it->start = it->start - change.removed + change.added;
            it->end = it->end - change.removed + change.added;
        }
    }
    auto at = rows.erase(begin, end);
    rows.insert(at, replacement.begin(), replacement.end());
}

void LineEdit::VisualLayout::update(Key next, std::string_view text,
                                    const gfx::FontCollection& fonts, bool matches) {
    const bool reuse = valid && matches && key == next;
    if (reuse && !pending) return;
    valid = false;
    if (reuse) {
        rewrap(text, fonts, *pending);
    } else {
        key = next;
        rows.clear();
        append(rows, text, 0, text.size(), fonts);
        reflowed = true;
    }
    pending.reset();
    valid = matches;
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
    const auto rows = visualLines(c);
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
    selectWithAffinity((e.mods & window::ModShift) ? anchor_ : next, next, affinity);
    return true;
}

size_t LineEdit::stepVisualHorizontal(int visualDelta, UiContext& c,
                                      gfx::CaretAffinity& outAffinity) const {
    const size_t ls = lineStart(value, cursor_);
    const size_t le = lineEnd(value, cursor_);
    const auto line = std::string_view(value).substr(ls, le - ls);
    size_t glyphBytes = 1;
    const auto run = shapeLine(line, c, glyphBytes);
    const size_t disp = toDisplayOffset(line, cursor_ - ls, glyphBytes);
    outAffinity = affinity_;
    const size_t nextDisp = run.visualStepCaret(disp, visualDelta, &outAffinity);
    const size_t next = ls + fromDisplayOffset(line, nextDisp, glyphBytes);
    if (next != cursor_ || outAffinity != affinity_ || !multiline_) return next;
    const bool stepBackLine = run.isRtl() ? (visualDelta > 0) : (visualDelta < 0);
    if (stepBackLine && ls > 0) {
        outAffinity = gfx::CaretAffinity::Upstream;
        return ls - 1;
    }
    if (!stepBackLine && le < value.size()) {
        outAffinity = gfx::CaretAffinity::Downstream;
        return le + 1;
    }
    return cursor_;
}

size_t LineEdit::collapseVisualSelection(int visualDelta, UiContext& c,
                                         gfx::CaretAffinity& outAffinity) const {
    outAffinity = visualDelta < 0 ? gfx::CaretAffinity::Downstream : gfx::CaretAffinity::Upstream;
    const size_t ls = lineStart(value, cursor_);
    if (ls != lineStart(value, anchor_)) {
        return visualDelta < 0 ? std::min(anchor_, cursor_) : std::max(anchor_, cursor_);
    }
    const size_t le = lineEnd(value, ls);
    const auto line = std::string_view(value).substr(ls, le - ls);
    size_t glyphBytes = 1;
    const auto run = shapeLine(line, c, glyphBytes);
    const int64_t xA = run.caretX26_6(toDisplayOffset(line, anchor_ - ls, glyphBytes));
    const int64_t xC = run.caretX26_6(toDisplayOffset(line, cursor_ - ls, glyphBytes), affinity_);
    if (xA == xC) return visualDelta < 0 ? std::min(anchor_, cursor_) : std::max(anchor_, cursor_);
    return (visualDelta < 0) == (xA < xC) ? anchor_ : cursor_;
}

size_t LineEdit::lineBoundary(bool home, UiContext& c) const {
    if (!useWrap()) return home ? lineStart(value, cursor_) : lineEnd(value, cursor_);
    const auto rows = visualLines(c);
    const auto& row = rows[visualLineIndex(rows, cursor_)];
    return home ? row.start : row.end;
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
    selectWithAffinity(extend ? anchor_ : next, next, nextAff);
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
    WeakRef<LineEdit> self(*this);
    bool handled = false;
    if (!altGr && (e.mods & (window::ModCtrl | window::ModSuper)))
        handled = command(e, c);
    else
        handled = navigate(e, c) || verticalKey(e, c) || editKey(e, c);
    if (handled && self.alive()) syncIme(&c);
    return handled;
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
    reconcileValue();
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
    if (auto edit = detail::EditorInput::take(*this, e, c)) return applyNativeEdit(*edit, c);
    reconcileValue();
    if (readOnly || passwordMode) {
        clearPreview();
        if (passwordMode) {
            undo_.clear();
            redo_.clear();
        }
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

gfx::ShapedRun LineEdit::shapeLine(std::string_view line, UiContext& c, size_t& glyphBytes) const {
    const auto& fonts = textFonts(c);
    gfx::TextShapeParams params;
    params.direction = baseDirection;
    glyphBytes = 1;
    if (!passwordMode) return gfx::TextLayout::shape(line, fonts, typeSize(), params, c.scale);
    const auto glyph = maskGlyph(fonts);
    glyphBytes = glyph.size();
    return gfx::TextLayout::shape(maskString(line, glyph), fonts, typeSize(), params, c.scale);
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
    const auto run = shapeLine(line, c, glyphBytes);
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
    const auto run = shapeLine(line, c, glyphBytes);
    const size_t disp = toDisplayOffset(line, rel, glyphBytes);
    const float align = lineAlignOffset(run, textBounds().width, c.scale);
    return {align + caretX(run, disp, c.scale, affinity_), float(run.width() / c.scale)};
}

std::pair<size_t, gfx::CaretAffinity> LineEdit::hitStop(float x, float y, UiContext& c) const {
    const auto b = textBounds();
    const auto rows = visualLines(c);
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
        select(lineStart(value, at), lineEnd(value, at));
    } else if (e.clickCount == 2) {
        auto [a, b] = wordRange(value, at);
        select(a, b);
    } else {
        selectWithAffinity((e.mods & window::ModShift) ? anchor_ : at, at, aff);
    }
    syncIme(&c);
}

bool LineEdit::onPointer(const PointerButtonEvent& e, UiContext& c) {
    if (e.button != MouseButton::Left) return false;
    reconcileValue();
    states.pressed = e.pressed;
    if (scrollPointer(e)) return true;
    overClear_ = hovered && contains(clearBounds(), e.x, e.y);
    if (!e.pressed) {
        dragSelect_ = false;
        if (std::exchange(clearPressed_, false) && overClear_ && hasClear()) {
            select(0, value.size());
            insertText({}, &c);
        }
        return true;
    }
    clearPressed_ = overClear_ && hasClear();
    if (!clearPressed_) selectAtPointer(e, c);
    return true;
}

bool LineEdit::onMove(const PointerMoveEvent& e, UiContext& c) {
    if (scrollGrab_ >= 0) {
        scrollFromPointer(e.y);
        return true;
    }
    const bool over = hovered && contains(clearBounds(), e.x, e.y);
    const bool changedHover = std::exchange(overClear_, over) != over;
    if (!states.pressed || clearPressed_ || !dragSelect_) return changedHover && hasClear();
    const auto [at, aff] = hitStop(e.x, e.y, c);
    selectWithAffinity(anchor_, at, aff);
    syncIme(&c);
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
    c->window->textInputChanged();
    if (bounds.empty()) return;
    updateViewport(*c, textBounds(), visualLines(*c), true);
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
    const auto run = shapeLine(line, c, glyphBytes);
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
    const auto rows = visualLines(c);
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
