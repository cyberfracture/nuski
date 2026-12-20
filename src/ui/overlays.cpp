// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/overlays.h>

namespace nuski::ui {
namespace {
void drawMenuCheck(Painter& p, UiContext& c, RectF box, Color color) {
    const auto r = c.physical(box);
    const auto col = UiContext::rgba(color);
    const float stroke = std::max(1.0f, 1.15f * c.scale);
    const float s = std::min(r.width, r.height);
    const float ox = r.x + (r.width - s) * 0.5f;
    const float oy = r.y + (r.height - s) * 0.5f;
    const gfx::Vec2 a{ox + s * 0.22f, oy + s * 0.54f};
    const gfx::Vec2 mid{ox + s * 0.42f, oy + s * 0.74f};
    const gfx::Vec2 b{ox + s * 0.80f, oy + s * 0.28f};
    p.drawCapsule(a, mid, stroke, col);
    p.drawCapsule(mid, b, stroke, col);
}

class MenuEntry final : public Button {
public:
    MenuEntry(std::string caption, std::function<void(UiContext&)> fire)
        : Button(std::move(caption), ButtonVariant::Ghost), fire_(std::move(fire)) {
        role = SemanticRole::MenuItem;
        states.focusable = false;
    }
    void activate(UiContext& c) override { fire_(c); }
    void paint(Painter& p, UiContext& c) override {
        paintBackground(p, c, 4);
        auto box = inset(bounds, 6, 0);
        if (states.checked)
            drawMenuCheck(p, c, {box.x, box.y + (box.height - 16) * 0.5f, 16, 16}, foreground(c));
        box.x += 20;
        box.width = std::max(0.f, box.width - 20.f);
        textTruncated = c.text(p, box, accessibleName, foreground(c));
    }

private:
    std::function<void(UiContext&)> fire_;
};

float itemHeight(const Widget& w) {
    return w.role == SemanticRole::MenuItem ? 32.f : 9.f;
}
} // namespace

PopupMenu::PopupMenu() : Widget(SemanticRole::Menu) {
    states.focusable = true;
}

Button& PopupMenu::addItem(std::string key, std::string title, bool checkable, bool checked) {
    size_t index = keys_.size();
    auto& item =
        emplace<MenuEntry>(std::move(title), [owner = WeakRef<PopupMenu>(*this), index](UiContext& c) {
            owner.invoke([&](PopupMenu& menu) { menu.choose(index, c); });
        });
    item.semanticId = semanticId + "/" + key;
    item.states.checked = checked;
    keys_.push_back(std::move(key));
    checkable_.push_back(checkable);
    if (children()[current_]->role != SemanticRole::MenuItem) current_ = index;
    return item;
}

void PopupMenu::addSeparator() {
    emplace<Divider>();
    keys_.emplace_back();
    checkable_.push_back(false);
}

SizeF PopupMenu::measure(float, float) {
    float width = minimumWidth;
    contentHeight_ = 8;
    for (auto& item : children()) {
        width = std::max(width, textWidth(item->accessibleName) + 46);
        contentHeight_ += itemHeight(*item);
    }
    return sized({width, contentHeight_});
}

void PopupMenu::layoutItems() {
    float y = bounds.y + 4 - offset_;
    for (size_t i = 0; i < children().size(); ++i) {
        auto& item = *children()[i];
        item.states.selected = i == current_ && item.role == SemanticRole::MenuItem && item.states.enabled;
        float h = itemHeight(item);
        auto b = inset({bounds.x, y, bounds.width, h}, 4, 0);
        if (item.role != SemanticRole::MenuItem) b = inset(b, 4, 4);
        item.arrange(b);
        y += h;
    }
}

void PopupMenu::arrange(RectF b) {
    bool resized = b.height != bounds.height;
    setBounds(b);
    offset_ = std::clamp(offset_, 0.f, std::max(0.f, contentHeight_ - bounds.height));
    layoutItems();
    if (resized) highlight(current_);
}

void PopupMenu::highlight(size_t i) {
    if (i >= children().size() || children()[i]->role != SemanticRole::MenuItem ||
        !children()[i]->states.enabled) {
        return;
    }
    current_ = i;
    if (bounds.empty()) return;
    auto b = children()[i]->bounds;
    if (b.y < bounds.y + 4)
        offset_ += b.y - bounds.y - 4;
    else if (b.bottom() > bounds.bottom() - 4)
        offset_ += b.bottom() - bounds.bottom() + 4;
    offset_ = std::clamp(offset_, 0.f, std::max(0.f, contentHeight_ - bounds.height));
    layoutItems();
}

void PopupMenu::step(int dir) {
    size_t n = children().size(), i = current_;
    for (size_t remaining = n; remaining; --remaining) {
        i = (i + (dir > 0 ? 1 : n - 1)) % n;
        if (children()[i]->role == SemanticRole::MenuItem && children()[i]->states.enabled) {
            highlight(i);
            return;
        }
    }
}

void PopupMenu::choose(size_t i, UiContext& c) {
    if (i >= keys_.size() || i >= children().size()) return;
    auto& item = *children()[i];
    if (!item.states.enabled || item.role != SemanticRole::MenuItem) return;
    if (checkable_[i]) item.states.checked = !item.states.checked;
    auto key = keys_[i];
    WeakRef<PopupMenu> self(*this);
    auto stack = OverlayStack::ancestor(*this);
    if (stack && stack->top() == this) stack->close(c);
    self.invoke([&](PopupMenu& menu) { menu.triggered.emit(key); });
}

void PopupMenu::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceRaised, 6);
    c.outline(p, bounds, c.theme.border, 6);
}

bool PopupMenu::onKey(const KeyEvent& e, UiContext& c) {
    switch (e.key) {
    case Key::Down:
        step(1);
        break;
    case Key::Up:
        step(-1);
        break;
    case Key::Home:
        current_ = children().empty() ? 0 : children().size() - 1;
        step(1);
        break;
    case Key::End:
        current_ = 0;
        step(-1);
        break;
    case Key::Return:
    case Key::Space:
        choose(current_, c);
        break;
    default:
        return false;
    }
    return true;
}

bool PopupMenu::onMove(const PointerMoveEvent& e, UiContext&) {
    for (size_t i = 0; i < children().size(); ++i)
        if (contains(children()[i]->bounds, e.x, e.y)) {
            highlight(i);
            return true;
        }
    return false;
}

bool PopupMenu::onScroll(const ScrollEvent& e, UiContext&) {
    if (!std::isfinite(e.deltaY)) return false;
    offset_ = std::clamp(offset_ + e.deltaY, 0.f, std::max(0.f, contentHeight_ - bounds.height));
    layoutItems();
    return true;
}

ModalDialog::ModalDialog(std::string title)
    : FlexBox(Direction::Column, 12, 18), heading(emplace<Label>(title, 19)),
      body(emplace<FlexBox>(Direction::Column, 8)), buttonBar(emplace<FlexBox>(Direction::Row, 8)) {
    role = SemanticRole::Dialog;
    accessibleName = std::move(title);
    states.focusable = true;
    preferred.width = 400;
    body.flexGrow = 1;
    buttonBar.justify = Justify::End;
}

void ModalDialog::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceRaised, 12);
    c.outline(p, bounds, c.theme.border, 12);
}

void ModalDialog::finish(bool result) {
    if (done_) return;
    accepted_ = result;
    auto* stack = OverlayStack::ancestor(*this);
    if (stack && stack->top() == this && context().invoke([&](UiContext& c) { stack->close(c); })) return;
    visible = false;
    done_ = true;
    finished.emit(result);
}

void ModalDialog::onDismiss(UiContext&) {
    if (std::exchange(done_, true)) return;
    finished.emit(accepted_);
}
void ModalDialog::accept() {
    finish(true);
}
void ModalDialog::reject() {
    finish(false);
}
bool ModalDialog::onKey(const KeyEvent& e, UiContext&) {
    if (e.key == Key::Return)
        accept();
    else if (e.key == Key::Escape)
        reject();
    else
        return false;
    return true;
}

ConfirmDialog::ConfirmDialog(std::string title, std::string message, std::string confirm)
    : ModalDialog(std::move(title)) {
    body.emplace<Label>(std::move(message));
    auto& cancel = buttonBar.emplace<Button>("Cancel", ButtonVariant::Ghost);
    auto& ok = buttonBar.emplace<Button>(std::move(confirm), ButtonVariant::Primary);
    keep(cancel.clicked.connect(WeakRef<ConfirmDialog>(*this), &ConfirmDialog::reject));
    keep(ok.clicked.connect(WeakRef<ConfirmDialog>(*this), &ConfirmDialog::accept));
}
} // namespace nuski::ui
