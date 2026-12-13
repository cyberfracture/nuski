#pragma once
#include <nuski/ui/ui_context.h>

namespace nuski::ui {
class GapBuffer {
public:
    size_t size() const { return bytes_.size() - (end_ - start_); }
    std::string str() const;
    void replace(size_t at, size_t count, std::string_view text);
    void insert(size_t at, std::string_view text) { replace(at, 0, text); }
    void erase(size_t at, size_t count) { replace(at, count, {}); }

private:
    void moveGap(size_t at);
    std::vector<char> bytes_;
    size_t start_{}, end_{};
};

class LineEdit : public Widget {
public:
    explicit LineEdit(std::string text = {});
    const std::string& text() const { return value; }
    void setText(std::string);
    void insert(std::string_view);
    size_t cursor() const { return cursor_; }
    size_t anchor() const { return anchor_; }
    void select(size_t anchor, size_t cursor);
    std::string selectedText() const;
    const std::string& preedit() const { return preedit_; }
    std::string placeholder;
    bool clearable{};
    void setLeadingMask(std::string baseKey, IconMask::Provider provider);
    window::CursorShape cursorShape() const override;
    Signal<> enterPressed, escapePressed;
    Signal<std::string> changed;
    void undo();
    void redo();
    void paint(Painter&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    void onCancel() override;
    bool onScroll(const ScrollEvent&, UiContext&) override;
    bool onText(const window::TextInputEvent&, UiContext&) override;
    bool onPreedit(const window::ImePreeditEvent&, UiContext&) override;
    void onFocus(bool) override;

protected:
    LineEdit(std::string text, bool multiline);

private:
    struct Edit {
        size_t start, anchor, cursor;
        std::string removed, added;
    };
    GapBuffer buffer_;
    std::vector<Edit> undo_, redo_;
    size_t anchor_{}, cursor_{}, preeditCursor_{};
    std::string preedit_;
    bool multiline_, reveal_{true};
    IconMask leading_;
    bool overClear_{}, clearPressed_{};
    bool hasClear() const;
    RectF clearBounds() const;
    RectF textBounds() const;
    void paintChrome(Painter&, UiContext&);
    float scrollX_{}, scrollY_{};
    void apply(size_t, size_t, std::string_view, size_t, size_t);
    void erase(bool previous);
    bool command(Key, UiContext&);
    bool editKey(const KeyEvent&);
    void revealCursor(UiContext&, RectF);
    bool navigate(const KeyEvent&);
    size_t vertical(bool down, UiContext&) const;
    size_t hit(float x, float y, UiContext&) const;
    float maxScroll() const;
    void paintLine(Painter&, UiContext&, RectF, size_t, std::string_view);
};

class TextEdit : public LineEdit {
public:
    explicit TextEdit(std::string text = {}) : LineEdit(std::move(text), true) {}
};
} // namespace nuski::ui
