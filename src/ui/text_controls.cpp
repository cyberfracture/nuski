#include <nuski/ui/text_controls.h>

namespace nuski::ui {
namespace {
constexpr float lineHeight = 21;

std::string normalize(std::string_view input, bool multiline) {
    std::string result;
    for (size_t i = 0; i < input.size(); ++i) {
        char b = input[i];
        if (b == '\r' && i + 1 < input.size() && input[i + 1] == '\n') continue;
        if (b == '\r' || b == '\n') b = multiline ? '\n' : ' ';
        result += b;
    }
    return result;
}

size_t boundary(std::string_view s, size_t offset) {
    if (!offset || offset >= s.size()) return std::min(offset, s.size());
    auto start = gfx::prevGrapheme(s, offset);
    return gfx::nextGrapheme(s, start);
}

size_t lineStart(std::string_view s, size_t pos) {
    return pos ? s.rfind('\n', pos - 1) + 1 : 0;
}

size_t lineEnd(std::string_view s, size_t pos) {
    return std::min(s.find('\n', pos), s.size());
}

size_t hitLine(std::string_view text, size_t start, float x, UiContext& c) {
    auto line = text.substr(start, lineEnd(text, start) - start);
    auto run = gfx::TextLayout::shape(line, c.font(), 14, c.scale);
    return start + run.hitTest(x * c.scale);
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
        auto count = at - start_;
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
        size_t growth = std::max(text.size(), size() / 2 + 64);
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

LineEdit::LineEdit(std::string text) : LineEdit(std::move(text), false) {
}
LineEdit::LineEdit(std::string text, bool multi)
    : Widget(multi ? SemanticRole::TextArea : SemanticRole::TextInput), multiline_(multi) {
    preferred = {200, multi ? 122.f : 34.f};
    states.focusable = true;
    setText(std::move(text));
}

void LineEdit::setText(std::string text) {
    undo_.clear();
    redo_.clear();
    auto input = normalize(text, multiline_);
    apply(0, buffer_.size(), input, input.size(), input.size());
    if (!states.focused) {
        scrollX_ = scrollY_ = 0;
        reveal_ = false;
    }
}

void LineEdit::select(size_t anchor, size_t cursor) {
    cursor_ = boundary(value, cursor);
    anchor_ = boundary(value, anchor);
    preedit_.clear();
    reveal_ = true;
}

std::string LineEdit::selectedText() const {
    auto [a, b] = std::minmax(cursor_, anchor_);
    return value.substr(a, b - a);
}

void LineEdit::apply(size_t start, size_t count, std::string_view input, size_t anchor, size_t cursor) {
    buffer_.replace(start, count, input);
    value = buffer_.str();
    select(anchor, cursor);
    changed.emit(value);
}

void LineEdit::insert(std::string_view text) {
    auto input = normalize(text, multiline_);
    size_t start = std::min(cursor_, anchor_);
    if (input.empty() && anchor_ == cursor_) return;
    if (undo_.size() >= 256) undo_.erase(undo_.begin());
    undo_.push_back({start, anchor_, cursor_, selectedText(), input});
    redo_.clear();
    size_t end = start + input.size();
    apply(start, undo_.back().removed.size(), input, end, end);
}

void LineEdit::undo() {
    if (undo_.empty()) return;
    redo_.push_back(std::move(undo_.back()));
    undo_.pop_back();
    auto& e = redo_.back();
    apply(e.start, e.added.size(), e.removed, e.anchor, e.cursor);
}

void LineEdit::redo() {
    if (redo_.empty()) return;
    undo_.push_back(std::move(redo_.back()));
    redo_.pop_back();
    auto& e = undo_.back();
    auto end = e.start + e.added.size();
    apply(e.start, e.removed.size(), e.added, end, end);
}

void LineEdit::erase(bool previous) {
    if (cursor_ != anchor_) return insert({});
    size_t old = anchor_;
    anchor_ = previous ? gfx::prevGrapheme(value, cursor_) : gfx::nextGrapheme(value, cursor_);
    if (anchor_ == cursor_) return;
    size_t start = std::min(anchor_, cursor_);
    auto removed = selectedText();
    if (undo_.size() >= 256) undo_.erase(undo_.begin());
    undo_.push_back({start, old, cursor_, removed, {}});
    redo_.clear();
    apply(start, removed.size(), {}, start, start);
}

bool LineEdit::command(Key k, UiContext& c) {
    switch (k) {
    case Key::A:
        select(0, value.size());
        break;
    case Key::C:
        c.copy(selectedText());
        break;
    case Key::X:
        c.copy(selectedText());
        insert({});
        break;
    case Key::V:
        insert(c.paste());
        break;
    case Key::Z:
        undo();
        break;
    case Key::Y:
        redo();
        break;
    default:
        return false;
    }
    return true;
}

size_t LineEdit::vertical(bool down, UiContext& c) const {
    auto start = lineStart(value, cursor_), end = lineEnd(value, cursor_);
    auto x = c.width(std::string_view(value).substr(start, cursor_ - start));
    if (down && end == value.size()) return end;
    if (!down && !start) return 0;
    return hitLine(value, down ? end + 1 : lineStart(value, start - 1), x, c);
}

bool LineEdit::navigate(const KeyEvent& e) {
    bool extend = e.mods & window::ModShift;
    bool collapse = !extend && anchor_ != cursor_;
    size_t next = cursor_;
    switch (e.key) {
    case Key::Left:
        next = collapse ? std::min(anchor_, cursor_) : gfx::prevGrapheme(value, cursor_);
        break;
    case Key::Right:
        next = collapse ? std::max(anchor_, cursor_) : gfx::nextGrapheme(value, cursor_);
        break;
    case Key::Home:
        next = lineStart(value, cursor_);
        break;
    case Key::End:
        next = lineEnd(value, cursor_);
        break;
    default:
        return false;
    }
    select(extend ? anchor_ : next, next);
    return true;
}

bool LineEdit::onKey(const KeyEvent& e, UiContext& c) {
    if (e.mods & (window::ModCtrl | window::ModSuper)) return command(e.key, c);
    if (navigate(e)) return true;
    if (multiline_ && (e.key == Key::Up || e.key == Key::Down)) {
        size_t next = vertical(e.key == Key::Down, c);
        select((e.mods & window::ModShift) ? anchor_ : next, next);
        return true;
    }
    return editKey(e);
}

bool LineEdit::editKey(const KeyEvent& e) {
    switch (e.key) {
    case Key::Return:
        if (multiline_)
            insert("\n");
        else
            enterPressed.emit();
        break;
    case Key::Escape:
        if (preedit_.empty()) escapePressed.emit();
        preedit_.clear();
        break;
    case Key::Backspace:
        erase(true);
        break;
    case Key::Delete:
        erase(false);
        break;
    default:
        if (e.text.empty()) return false;
        insert(e.text);
    }
    return true;
}

bool LineEdit::onText(const window::TextInputEvent& e, UiContext&) {
    insert(e.text);
    return true;
}
bool LineEdit::onPreedit(const window::ImePreeditEvent& e, UiContext&) {
    preedit_ = normalize(e.text, false);
    preeditCursor_ = boundary(preedit_, e.cursorEnd);
    reveal_ = true;
    return true;
}
void LineEdit::onFocus(bool focused) {
    preedit_.clear();
    reveal_ = focused;
}

void LineEdit::setLeadingMask(std::string baseKey, IconMask::Provider provider) {
    leading_.setProvider(std::move(baseKey), std::move(provider));
    reveal_ = true;
}

bool LineEdit::hasClear() const {
    return clearable && !multiline_ && !value.empty();
}

RectF LineEdit::clearBounds() const {
    return {bounds.right() - 30, bounds.y + (bounds.height - 26) / 2, 26, 26};
}

RectF LineEdit::textBounds() const {
    auto b = inset(bounds, 8, 6);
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

size_t LineEdit::hit(float x, float y, UiContext& c) const {
    auto b = textBounds();
    size_t start = 0;
    float dy = y - b.y + scrollY_;
    while (dy >= lineHeight && start < value.size()) {
        auto end = lineEnd(value, start);
        if (end == value.size()) break;
        start = end + 1;
        dy -= lineHeight;
    }
    return hitLine(value, start, x - b.x + scrollX_, c);
}

bool LineEdit::onPointer(const PointerButtonEvent& e, UiContext& c) {
    if (e.button != MouseButton::Left) return false;
    states.pressed = e.pressed;
    overClear_ = hovered && contains(clearBounds(), e.x, e.y);
    if (!e.pressed) {
        if (std::exchange(clearPressed_, false) && overClear_ && hasClear()) {
            select(0, value.size());
            insert({});
        }
        return true;
    }
    clearPressed_ = overClear_ && hasClear();
    if (clearPressed_) return true;
    size_t at = hit(e.x, e.y, c);
    select((e.mods & window::ModShift) ? anchor_ : at, at);
    return true;
}

bool LineEdit::onMove(const PointerMoveEvent& e, UiContext& c) {
    bool over = hovered && contains(clearBounds(), e.x, e.y);
    bool changedHover = std::exchange(overClear_, over) != over;
    if (!states.pressed || clearPressed_) return changedHover && hasClear();
    select(anchor_, hit(e.x, e.y, c));
    return true;
}

void LineEdit::onCancel() {
    Widget::onCancel();
    clearPressed_ = overClear_ = false;
}

float LineEdit::maxScroll() const {
    float lines = 1 + std::count(value.begin(), value.end(), '\n');
    return std::max(0.f, lines * lineHeight + 12 - bounds.height);
}
bool LineEdit::onScroll(const ScrollEvent& e, UiContext&) {
    if (!multiline_) return false;
    float next = std::clamp(scrollY_ + e.deltaY, 0.f, maxScroll());
    if (next == scrollY_) return false;
    scrollY_ = next;
    reveal_ = false;
    return true;
}

void LineEdit::paintLine(Painter& p, UiContext& c, RectF box, size_t start, std::string_view line) {
    auto xAt = [&](size_t pos) { return box.x + c.width(line.substr(0, pos - start)); };
    size_t end = start + line.size();
    auto [a, b] = std::minmax(cursor_, anchor_);
    if (a < b && a <= end && b > start) {
        float left = xAt(std::max(a, start));
        float right = b > end ? box.right() : xAt(b);
        c.fill(p, {left, box.y, right - left, box.height}, c.theme.selection);
    }
    if (!states.focused || cursor_ < start || cursor_ > end) {
        c.text(p, box, line, c.theme.text, 14, false, false);
        return;
    }
    auto shown = std::string(line).insert(cursor_ - start, preedit_);
    c.text(p, box, shown, c.theme.text, 14, false, false);
    float x = xAt(cursor_);
    if (!preedit_.empty()) c.fill(p, {x, box.bottom() - 1, c.width(preedit_), 1}, c.theme.accent);
    x += c.width(std::string_view(preedit_).substr(0, preeditCursor_));
    RectF caret{x, box.y + 2, 1, lineHeight - 4};
    c.fill(p, caret, c.theme.text);
    if (c.window) c.window->setImeCursorRect(caret);
}

void LineEdit::paintChrome(Painter& p, UiContext& c) {
    auto& t = c.theme;
    c.fill(p, bounds, t.surfaceSunken, 5);
    c.outline(p, bounds, hovered ? t.borderStrong : t.border, 5);
    if (multiline_) return;
    if (leading_)
        leading_.draw(p, c, {bounds.x + 8, bounds.y + (bounds.height - 18) / 2, 18, 18}, t.textSecondary);
    if (!hasClear()) return;
    auto button = clearBounds();
    bool hot = hovered && overClear_;
    if (hot) c.fill(p, inset(button, 2, 2), clearPressed_ ? t.surfacePressed : t.surfaceHover, 11);
    auto r = c.physical(inset(button, 9, 9));
    auto color = c.rgba(hot ? t.text : t.textSecondary);
    p.drawCapsule({r.x, r.y}, {r.right(), r.bottom()}, c.scale, color);
    p.drawCapsule({r.right(), r.y}, {r.x, r.bottom()}, c.scale, color);
}

void LineEdit::paint(Painter& p, UiContext& c) {
    paintChrome(p, c);
    auto b = textBounds();
    if (value.empty() && preedit_.empty())
        c.text(p, {b.x, b.y, b.width, lineHeight}, placeholder, c.theme.textMuted);
    if (reveal_ && states.focused) revealCursor(c, b);
    p.pushClip(c.physical(b));
    float y = b.y - scrollY_;
    for (size_t start = 0; start <= value.size() && y < b.bottom();) {
        auto end = lineEnd(value, start);
        if (y + lineHeight > b.y)
            paintLine(p, c, {b.x - scrollX_, y, b.width + scrollX_, lineHeight}, start,
                      std::string_view(value).substr(start, end - start));
        y += lineHeight;
        start = end + 1;
    }
    p.popClip();
}

void LineEdit::revealCursor(UiContext& c, RectF b) {
    float y = lineHeight * std::count(value.begin(), value.begin() + cursor_, '\n');
    scrollY_ = std::clamp(std::max(y + lineHeight - b.height, std::min(y, scrollY_)), 0.f, maxScroll());
    auto start = lineStart(value, cursor_);
    float x = c.width(std::string_view(value).substr(start, cursor_ - start)) + c.width(preedit_);
    scrollX_ = std::max(0.f, std::max(x + 2 - b.width, std::min(x, scrollX_)));
    reveal_ = false;
}
} // namespace nuski::ui
