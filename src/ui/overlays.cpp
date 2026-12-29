// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/overlays.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/icons.h>
#include "chrome.h"
#include "vertical_bar.h"

#include <algorithm>
#include <unordered_map>
#include <utility>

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

constexpr float padding = 6.f;
constexpr float itemInset = 8.f;

struct MenuColumns {
    float check{}, title{}, shortcut{}, arrow{};
    float hintWidth() const { return shortcut > 0 ? shortcut + 24.f : 0.f; }
    float width() const { return 2 * (padding + itemInset) + check + title + hintWidth() + arrow; }
};

float menuTextSize(bool compact) {
    return compact ? 12.5f : 14.f;
}

float itemHeight(const Widget& w, bool compact) {
    if (w.role != SemanticRole::MenuItem) return 9.f;
    return compact ? 24.f : 28.f;
}

float menuScrollbarGutter(float contentHeight, float height) {
    return (contentHeight > height) ? detail::VerticalBar::gutter : 0.f;
}

bool sameWidget(WeakRef<Widget> ref, const Widget* ptr) {
    bool same = false;
    ref.invoke([&](const Widget& w) { same = &w == ptr; });
    return same;
}

template <class Row>
NodeId rowIdAt(const std::vector<Row>& rows, std::size_t index) noexcept {
    return index < rows.size() ? rows[index].id : 0;
}

template <class Row>
void rebuildRowsForChildren(std::vector<Row>& rows,
                            const std::vector<std::unique_ptr<Widget>>& kids) {
    std::unordered_map<NodeId, Row> byId;
    byId.reserve(rows.size());
    for (auto& row : rows) byId.emplace(row.id, std::move(row));
    rows.clear();
    rows.reserve(kids.size());
    for (const auto& child : kids) {
        const NodeId id = child->nodeId();
        if (auto it = byId.find(id); it != byId.end())
            rows.push_back(std::move(it->second));
        else
            rows.push_back({id, {}, false, false, {}});
    }
}

template <class Row>
std::size_t findRowIndexById(const std::vector<Row>& rows, NodeId id) noexcept {
    if (id == 0) return PopupMenu::kNoHighlight;
    const auto it = std::find_if(rows.begin(), rows.end(),
                                 [id](const Row& row) { return row.id == id; });
    return it == rows.end() ? PopupMenu::kNoHighlight
                            : static_cast<std::size_t>(it - rows.begin());
}
} // namespace

class PopupMenu::MenuEntry final : public Button {
public:
    explicit MenuEntry(std::string caption)
        : Button(std::move(caption), ButtonVariant::Ghost) {
        role = SemanticRole::MenuItem;
        states.focusable = false;
    }

    std::string shortcut;
    IconMask arrow;
    MenuColumns columns;
    std::uint64_t pressEpoch_{0};
    bool managedPress_{false};

    std::string semanticDescription() const override { return shortcut; }
    void activate(UiContext& c) override {
        if (auto* menu = dynamic_cast<PopupMenu*>(parent())) menu->chooseEntry(*this, c);
    }

    bool staleManagedPress(const PopupMenu* menu) const noexcept {
        return managedPress_ && menu && pressEpoch_ != menu->managedEpoch_;
    }

    bool onPointer(const PointerButtonEvent& e, UiContext& c) override {
        const auto* menu = dynamic_cast<const PopupMenu*>(parent());
        if (e.button == MouseButton::Left && e.pressed) {
            managedPress_ = menu && menu->isWidgetManaged(*this);
            pressEpoch_ = menu ? menu->managedEpoch_ : 0;
        } else if (e.button == MouseButton::Left) {
            const bool stale = staleManagedPress(menu);
            managedPress_ = false;
            if (stale) {
                states.pressed = false;
                return true;
            }
        }
        return Button::onPointer(e, c);
    }

    bool onMove(const PointerMoveEvent& e, UiContext& c) override {
        if (staleManagedPress(dynamic_cast<const PopupMenu*>(parent()))) {
            states.pressed = false;
            return false;
        }
        return Button::onMove(e, c);
    }

    void paint(Painter& p, UiContext& c) override {
        const auto& t = c.theme;
        const Color bg = states.selected ? t.selection : t.surfaceRaised;
        const Color fg = states.enabled ? ensureContrast(states.selected ? t.onSelection : t.text, bg)
                                        : t.textDisabled;
        if (states.selected) c.surface(p, bounds, bg, c.itemRadius(), selectionRim(c));
        auto box = inset(bounds, itemInset, 0);
        if (states.checked)
            drawMenuCheck(p, c, {box.x, box.y + (box.height - 16) * 0.5f, 16, 16}, fg);
        if (arrow) {
            const RectF slot{box.right() - columns.arrow, box.y, columns.arrow, box.height};
            if (c.compactMetrics()) c.drawChevron(p, slot, fg, UiContext::Chevron::Right);
            else arrow.draw(p, c, slot, fg);
        }
        paintText(p, c, box, fg, bg);
    }

private:
    Color selectionRim(const UiContext& c) const {
        const auto* menu = dynamic_cast<const PopupMenu*>(parent());
        if (c.focusVisible() || (menu && menu->keyboardCue_))
            return chrome::ChromePalette(c.theme).selectionRim;
        return {0, 0, 0, 0};
    }

    void paintText(Painter& p, UiContext& c, RectF box, Color fg, Color bg) {
        const float right = box.right() - columns.arrow;
        box.x += columns.check;
        box.width = std::max(0.f, right - box.x - columns.hintWidth());
        textTruncated = c.text(p, box, accessibleName, fg, menuTextSize(c.compactMetrics()));
        if (shortcut.empty()) return;
        const float shortcutWidth = std::min(c.width(shortcut, 12), std::max(0.f, right - box.right()));
        const Color muted = states.enabled ? ensureContrast(c.theme.textMuted, bg) : fg;
        textTruncated |= c.text(p, {right - shortcutWidth, box.y, shortcutWidth, box.height},
                                shortcut, muted, 12);
    }
};

struct PopupMenu::RetireGuard {
    WeakRef<UiContext> ctx;
    std::vector<std::unique_ptr<Widget>> menus;
    void detachClosed(const std::vector<WeakRef<PopupMenu>>& chain) {
        for (const auto& target : chain) {
            target.invoke([&](PopupMenu& menu) {
                if (menu.visible) return;
                if (auto* stack = dynamic_cast<OverlayStack*>(menu.parent())) {
                    if (auto owned = stack->take(menu)) {
                        auto& dest = menu.retireBucket_ ? *menu.retireBucket_ : menus;
                        dest.push_back(std::move(owned));
                    }
                }
            });
        }
    }
    ~RetireGuard() {
        ctx.invoke([&](UiContext& live) {
            for (auto& w : menus) PopupMenu::retireWidget(live, std::move(w));
        });
    }
};

struct PopupMenu::BucketScope {
    std::vector<WeakRef<PopupMenu>> claimed;
    void claim(const WeakRef<PopupMenu>& target, std::vector<std::unique_ptr<Widget>>* bucket) {
        target.invoke([&](PopupMenu& menu) {
            if (menu.retireBucket_) return;
            menu.retireBucket_ = bucket;
            claimed.push_back(target);
        });
    }
    BucketScope(const std::vector<WeakRef<PopupMenu>>& chain,
                std::vector<std::unique_ptr<Widget>>* bucket) {
        claimed.reserve(chain.size());
        for (const auto& target : chain) claim(target, bucket);
    }
    BucketScope(PopupMenu& menu, std::vector<std::unique_ptr<Widget>>* bucket) {
        claim(WeakRef<PopupMenu>(menu), bucket);
    }
    ~BucketScope() {
        for (auto it = claimed.rbegin(); it != claimed.rend(); ++it) {
            it->invoke([](PopupMenu& menu) { menu.retireBucket_ = nullptr; });
        }
    }
};

void PopupMenu::retireWidget(UiContext& c, std::unique_ptr<Widget> w) {
    ActionRegistry::retireLater(c, std::move(w));
}

void PopupMenu::deferRemoval(UiContext* c, std::unique_ptr<Widget> removed) {
    if (!removed) return;
    if (retireBucket_) {
        removed->visible = false;
        retireBucket_->push_back(std::move(removed));
    } else if (c) {
        retireWidget(*c, std::move(removed));
    }
}

size_t PopupMenu::resolveSubmenuRow(NodeId rowId) {
    syncRowsWithChildren();
    const size_t idx = findRowIndexById(rows_, rowId);
    return idx != kNoHighlight && hasSubmenu(idx) ? idx : kNoHighlight;
}

OverlayStack* PopupMenu::activeOverlayStack() {
    auto* stack = OverlayStack::ancestor(*this);
    return stack && stack->top() == this ? stack : nullptr;
}

PopupMenu::PopupMenu() : Widget(SemanticRole::Menu) {
    states.focusable = true;
    focusVisual = FocusVisual::Never;
}

Button& PopupMenu::addItem(std::string key, std::string title, bool checkable, bool checked,
                           std::string shortcutHint) {
    syncRowsWithChildren();
    auto& item = emplace<MenuEntry>(std::move(title));
    item.semanticId = semanticId + "/" + key;
    item.states.checked = checked;
    item.shortcut = std::move(shortcutHint);
    rows_.push_back({item.nodeId(), std::move(key), checkable, false, {}});
    syncedStructureVersion_ = structureVersion();
    return item;
}

Button& PopupMenu::addManagedItem(std::string key, std::string title, bool checkable, bool checked,
                                  std::string shortcutHint) {
    auto& item = addItem(std::move(key), std::move(title), checkable, checked, std::move(shortcutHint));
    rows_.back().managed = true;
    return item;
}

void PopupMenu::addManagedSeparator() {
    addSeparator();
    rows_.back().managed = true;
}

bool PopupMenu::submenuStillMounted() const noexcept {
    bool mounted = false;
    openSubmenu_.invoke([&](PopupMenu& child) {
        mounted = child.visible && OverlayStack::ancestor(child) != nullptr;
    });
    return mounted;
}

void PopupMenu::dismissOpenSubmenus() {
    const WeakRef<PopupMenu> self(*this);
    auto* c = contextPtr();
    cancelHover(c ? c->loop : nullptr);
    lastMove_.reset();
    if (c) closeSubmenus(*c);
    if (!self.alive()) return;
    if (!submenuStillMounted()) {
        openIndex_ = kNoHighlight;
        openSubmenu_ = {};
    }
}

void PopupMenu::syncRowsWithChildren() {
    if (syncedStructureVersion_ == structureVersion()) {
        if (!submenuStillMounted()) {
            openIndex_ = kNoHighlight;
            openSubmenu_ = {};
        }
        return;
    }
    const NodeId highlightedId = rowIdAt(rows_, current_);
    const NodeId openId = rowIdAt(rows_, openIndex_);
    rebuildRowsForChildren(rows_, children());
    syncedStructureVersion_ = structureVersion();
    current_ = findRowIndexById(rows_, highlightedId);
    if (!submenuStillMounted()) {
        openIndex_ = kNoHighlight;
        openSubmenu_ = {};
    } else {
        openIndex_ = findRowIndexById(rows_, openId);
    }
}

bool PopupMenu::isCheckable(size_t index) const noexcept {
    return index < rows_.size() && rows_[index].checkable;
}

bool PopupMenu::isWidgetManaged(const Widget& w) const noexcept {
    const std::size_t idx = findRowIndexById(rows_, w.nodeId());
    return idx != kNoHighlight && rows_[idx].managed;
}

void PopupMenu::cancelManagedPresses() {
    ++managedEpoch_;
    syncRowsWithChildren();
    auto* c = contextPtr();
    const std::size_t n = std::min(rows_.size(), children().size());
    for (std::size_t i = 0; i < n; ++i) {
        if (!rows_[i].managed) continue;
        if (c && c->captured() == children()[i].get()) c->cancelCapture();
        else children()[i]->onCancel();
    }
}

void PopupMenu::setManagedTrigger(std::function<void(std::string_view)> trigger) {
    managedTrigger_ = std::move(trigger);
}

bool PopupMenu::matchesManagedLayout(const std::vector<std::string>& resolved) {
    syncRowsWithChildren();
    if (children().size() != rows_.size()) return false;
    std::size_t pos = 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (!rows_[i].managed) continue;
        if (pos >= resolved.size()) return false;
        const bool isEntry = dynamic_cast<const MenuEntry*>(children()[i].get()) != nullptr;
        if (isEntry == resolved[pos].empty() || rows_[i].key != resolved[pos]) return false;
        ++pos;
    }
    return pos == resolved.size();
}

void PopupMenu::clearManagedItems() {
    const WeakRef<PopupMenu> self(*this);
    dismissOpenSubmenus();
    if (!self.alive()) return;
    ++managedEpoch_;
    syncRowsWithChildren();
    managedTrigger_ = {};
    auto* c = contextPtr();
    const NodeId openId = rowIdAt(rows_, openIndex_);
    for (std::size_t i = std::min(children().size(), rows_.size()); i > 0; --i) {
        const std::size_t idx = i - 1;
        if (!rows_[idx].managed) continue;
        deferRemoval(c, take(*children()[idx]));
    }
    std::erase_if(rows_, [](const RowMeta& row) { return row.managed; });
    syncedStructureVersion_ = structureVersion();
    if (submenuStillMounted()) {
        openIndex_ = findRowIndexById(rows_, openId);
    } else {
        openIndex_ = kNoHighlight;
        openSubmenu_ = {};
    }
    current_ = kNoHighlight;
}

bool PopupMenu::syncManagedEntry(std::string_view key, const ManagedEntryState& state) {
    syncRowsWithChildren();
    bool matched = false;
    const std::size_t n = std::min(rows_.size(), children().size());
    for (std::size_t i = 0; i < n; ++i) {
        if (!rows_[i].managed || rows_[i].key != key) continue;
        rows_[i].checkable = state.checkable;
        if (auto* entry = dynamic_cast<MenuEntry*>(children()[i].get())) {
            entry->shortcut = state.shortcut;
            entry->states.enabled = state.enabled;
            entry->accessibleName = state.label;
            entry->states.checked = state.checkable && state.checked;
            matched = true;
        }
    }
    return matched;
}

void PopupMenu::chooseEntry(const Widget& entry, UiContext& c) {
    for (size_t i = 0; i < children().size(); ++i) {
        if (children()[i].get() == &entry) {
            choose(i, c);
            return;
        }
    }
}

Button& PopupMenu::addSubmenu(std::string key, std::string title,
                              std::function<void(PopupMenu&)> populate) {
    auto& item = static_cast<MenuEntry&>(addItem(std::move(key), std::move(title)));
    item.arrow.setProvider("menu/chevronRight", [](unsigned px) {
        return icons::render(icons::chevronRight, px);
    });
    rows_.back().submenu = std::move(populate);
    return item;
}

void PopupMenu::addSeparator() {
    syncRowsWithChildren();
    auto& div = emplace<Divider>();
    rows_.push_back({div.nodeId(), {}, false, false, {}});
    syncedStructureVersion_ = structureVersion();
}

SizeF PopupMenu::measure(float, float height) {
    syncRowsWithChildren();
    MenuColumns columns;
    contentHeight_ = 2 * padding;
    for (size_t i = 0; i < children().size(); ++i) {
        contentHeight_ += itemHeight(*children()[i], compactMetrics());
        auto* item = dynamic_cast<MenuEntry*>(children()[i].get());
        if (!item) continue;
        if (isCheckable(i) || item->states.checked) columns.check = 22;
        if (item->arrow) columns.arrow = 18;
        columns.title = std::max(columns.title, textWidth(item->accessibleName, menuTextSize(compactMetrics())));
        columns.shortcut = std::max(columns.shortcut, textWidth(item->shortcut, 12));
    }
    for (auto& child : children())
        if (auto* item = dynamic_cast<MenuEntry*>(child.get())) item->columns = columns;
    const float gutter = menuScrollbarGutter(contentHeight_, height);
    return sized({std::max(minimumWidth, columns.width() + gutter), contentHeight_});
}

void PopupMenu::layoutItems() {
    syncRowsWithChildren();
    const bool scrolling = contentHeight_ > bounds.height;
    const auto margin = compactMetrics() ? 2.f : padding;
    float y = bounds.y + padding - offset_;
    for (size_t i = 0; i < children().size(); ++i) {
        auto& item = *children()[i];
        item.states.selected = i == current_ && item.role == SemanticRole::MenuItem && item.states.enabled;
        float h = itemHeight(item, compactMetrics());
        auto b = inset({bounds.x, y, bounds.width, h}, margin, 0);
        if (scrolling) b.width = std::max(0.f, b.width - detail::VerticalBar::gutter);
        if (item.role != SemanticRole::MenuItem) b = inset(b, 4, 4);
        item.arrange(b);
        y += h;
    }
}

void PopupMenu::arrange(RectF b) {
    syncRowsWithChildren();
    bool resized = b.height != bounds.height;
    setBounds(b);
    offset_ = std::clamp(offset_, 0.f, std::max(0.f, contentHeight_ - bounds.height));
    layoutItems();
    if (resized && current_ != kNoHighlight) setHighlight(current_);
}

size_t PopupMenu::itemAt(float x, float y) const {
    for (size_t i = 0; i < children().size(); ++i) {
        const auto& item = *children()[i];
        if (item.visible && item.role == SemanticRole::MenuItem && contains(item.clippedBounds, x, y))
            return i;
    }
    return kNoHighlight;
}

bool PopupMenu::selectable(size_t i) const {
    return i < children().size() && children()[i]->role == SemanticRole::MenuItem &&
           children()[i]->states.enabled && children()[i]->visible;
}

bool PopupMenu::hasSubmenu(size_t i) const {
    return i < rows_.size() && rows_[i].submenu && selectable(i);
}

bool PopupMenu::isLeafItem(size_t i) const {
    return i != kNoHighlight && selectable(i) && i < rows_.size() && !rows_[i].submenu;
}

void PopupMenu::highlight(size_t i) {
    syncRowsWithChildren();
    keyboardCue_ = i != kNoHighlight;
    setHighlight(i);
}

void PopupMenu::setHighlight(size_t i) {
    syncRowsWithChildren();
    if (i != kNoHighlight && !selectable(i)) return;
    current_ = i;
    if (i == kNoHighlight || bounds.empty()) {
        layoutItems();
        return;
    }
    auto b = children()[i]->bounds;
    if (b.y < bounds.y + padding)
        offset_ += b.y - bounds.y - padding;
    else if (b.bottom() > bounds.bottom() - padding)
        offset_ += b.bottom() - bounds.bottom() + padding;
    offset_ = std::clamp(offset_, 0.f, std::max(0.f, contentHeight_ - bounds.height));
    layoutItems();
}

void PopupMenu::highlightFirst() {
    syncRowsWithChildren();
    current_ = kNoHighlight;
    step(1);
}

void PopupMenu::step(int dir) {
    syncRowsWithChildren();
    const size_t n = children().size();
    if (!n) return;
    size_t i = current_;
    if (i == kNoHighlight) i = dir > 0 ? n - 1 : 0;
    for (size_t remaining = n; remaining; --remaining) {
        i = (i + (dir > 0 ? 1 : n - 1)) % n;
        if (selectable(i)) return highlight(i);
    }
    highlight(kNoHighlight);
}

void PopupMenu::closeSubmenus(UiContext& c) {
    auto child = openSubmenu_;
    child.invoke([&](PopupMenu& menu) {
        if (menu.visible) menu.closeSubmenus(c);
    });
    child.invoke([&](PopupMenu& menu) {
        if (auto* stack = OverlayStack::ancestor(menu); stack && stack->top() == &menu)
            stack->close(c);
    });
}

std::unique_ptr<PopupMenu> PopupMenu::makeSubmenu(size_t index, bool keyboard) {
    const WeakRef<PopupMenu> self(*this);
    const NodeId rowId = rowIdAt(rows_, index);
    auto child = std::make_unique<PopupMenu>();
    child->semanticId = semanticId + "/" + rows_[index].key + "/submenu";
    child->parentMenu_ = self;
    auto populate = rows_[index].submenu;
    populate(*child);
    if (!self.alive() || resolveSubmenuRow(rowId) == kNoHighlight) return {};
    if (keyboard) child->highlightFirst();
    child->keep(child->crossed.connect(self, [](PopupMenu& parent, int direction) {
        if (direction > 0) parent.crossed.emit(direction);
    }));
    return child;
}

void PopupMenu::openSubmenu(size_t index, UiContext& c, bool keyboard) {
    syncRowsWithChildren();
    if (openIndex_ == index && openSubmenu_.alive()) return;
    const NodeId rowId = rowIdAt(rows_, index);
    WeakRef<PopupMenu> self(*this);
    // Dismissing the previous child clears its corridor. Keep the new row's origin.
    const auto origin = lastMove_;
    closeSubmenus(c);
    if (!self.alive()) return;
    const size_t idx = resolveSubmenuRow(rowId);
    if (idx == kNoHighlight) return;
    lastMove_ = origin;
    auto child = makeSubmenu(idx, keyboard);
    if (!child) return;
    const size_t finalIdx = resolveSubmenuRow(rowId);
    auto* stack = activeOverlayStack();
    if (finalIdx == kNoHighlight || !stack) return;
    auto anchor = children()[finalIdx]->bounds;
    anchor = {contentHeight_ > bounds.height ? bounds.right() : anchor.right(), anchor.y - padding, 0, 0};
    openSubmenu_ = WeakRef<PopupMenu>(*child);
    openIndex_ = finalIdx;
    stack->push(std::move(child), c, anchor, WeakRef<Widget>(*this));
}

void PopupMenu::closeMenuChain(UiContext& c) {
    WeakRef<PopupMenu> current(*this);
    while (current.alive()) {
        WeakRef<PopupMenu> parent;
        current.invoke([&](PopupMenu& menu) {
            auto* stack = OverlayStack::ancestor(menu);
            if (!stack || stack->top() != &menu) return;
            parent = menu.parentMenu_;
            stack->close(c);
        });
        current = parent;
    }
}

std::vector<WeakRef<PopupMenu>> PopupMenu::ancestorChain() {
    std::vector<WeakRef<PopupMenu>> chain;
    for (WeakRef<PopupMenu> cur(*this); cur.alive() && chain.size() < 64;) {
        chain.push_back(cur);
        WeakRef<PopupMenu> next;
        cur.invoke([&](const PopupMenu& menu) { next = menu.parentMenu_; });
        cur = next;
    }
    return chain;
}

void PopupMenu::chooseLeaf(size_t i, UiContext& c) {
    syncRowsWithChildren();
    if (!isLeafItem(i)) return;
    if (rows_[i].checkable) children()[i]->states.checked = !children()[i]->states.checked;
    auto key = rows_[i].key;
    auto fireManaged =
        rows_[i].managed ? managedTrigger_ : std::function<void(std::string_view)>{};
    auto chain = ancestorChain();
    const WeakRef<PopupMenu> self(*this);
    RetireGuard keepAlive{WeakRef<UiContext>(c), {}};
    BucketScope scope{chain, &keepAlive.menus};
    closeSubmenus(c);
    self.invoke([&](PopupMenu& menu) { menu.closeMenuChain(c); });
    keepAlive.detachClosed(chain);
    for (auto& target : chain) target.invoke([&](PopupMenu& menu) { menu.triggered.emit(key); });
    if (fireManaged) fireManaged(key);
}

void PopupMenu::reopenSubmenuRow(size_t i, UiContext& c) {
    const WeakRef<PopupMenu> self(*this);
    const WeakRef<Widget> clickedRow(*children()[i]);
    closeSubmenus(c);
    self.invoke([&](PopupMenu& menu) {
        menu.syncRowsWithChildren();
        if (!menu.visible || !menu.hasSubmenu(i)) return;
        if (!sameWidget(clickedRow, menu.children()[i].get())) return;
        menu.keyboardCue_ = false;
        menu.setHighlight(i);
        menu.openSubmenu(i, c, false);
    });
}

void PopupMenu::choose(size_t i, UiContext& c, bool keyboard) {
    syncRowsWithChildren();
    if (!selectable(i) || i >= rows_.size()) return;
    if (rows_[i].submenu) {
        openSubmenu(i, c, keyboard);
        return;
    }
    chooseLeaf(i, c);
}

void PopupMenu::paint(Painter& p, UiContext& c) {
    c.surface(p, bounds, c.theme.surfaceRaised, c.surfaceRadius(8), c.theme.border);
    const detail::VerticalBar bar(inset(bounds, 1, 1), contentHeight_ - bounds.height, offset_);
    bar.paint(p, c, scrollGrab_ >= 0);
}

bool PopupMenu::navigate(Key key) {
    switch (key) {
    case Key::Down: step(1); break;
    case Key::Up: step(-1); break;
    case Key::Home: highlightFirst(); break;
    case Key::End:
        current_ = kNoHighlight;
        step(-1);
        break;
    default: return false;
    }
    return true;
}

void PopupMenu::cross(int direction, UiContext& c) {
    keyboardCue_ = true;
    if (direction < 0 && parentMenu_.alive()) {
        parentMenu_.invoke([](PopupMenu& parent) { parent.keyboardCue_ = true; });
        if (auto* stack = OverlayStack::ancestor(*this)) stack->close(c);
    } else if (direction > 0 && hasSubmenu(current_)) {
        openSubmenu(current_, c, true);
    } else {
        crossed.emit(direction);
    }
}

bool PopupMenu::onKey(const KeyEvent& e, UiContext& c) {
    syncRowsWithChildren();
    lastMove_.reset();
    cancelAncestorHover(c);
    cancelHover(c.loop);
    if (navigate(e.key)) return true;
    if (e.key == Key::Left || e.key == Key::Right) {
        cross(e.key == Key::Left ? -1 : 1, c);
        return true;
    }
    if (e.key != Key::Return && e.key != Key::Space) return false;
    if (!e.repeat) choose(current_, c, true);
    return true;
}

void PopupMenu::cancelHover(EventLoop* loop) {
    ++hoverGeneration_;
    if (hoverTimer_ && loop) loop->cancelTimer(hoverTimer_);
    hoverTimer_ = 0;
    pendingIndex_ = kNoHighlight;
    pendingRowId_ = 0;
}

void PopupMenu::cancelAncestorHover(UiContext& c) {
    parentMenu_.invoke([&](PopupMenu& parent) {
        parent.lastMove_.reset();
        parent.cancelHover(c.loop);
        parent.cancelAncestorHover(c);
    });
}

void PopupMenu::onCancel() {
    scrollGrab_ = -1;
    Widget::onCancel();
    lastMove_.reset();
    auto* c = contextPtr();
    cancelHover(c ? c->loop : nullptr);
}

void PopupMenu::onDismiss(UiContext& c) {
    lastMove_.reset();
    cancelHover(c.loop);
    cancelAncestorHover(c);
    parentMenu_.invoke([](PopupMenu& parent) {
        parent.openSubmenu_ = {};
        parent.openIndex_ = kNoHighlight;
    });
    RetireGuard local{WeakRef<UiContext>(c), {}};
    BucketScope localScope{*this, &local.menus};
    if (!visible) {
        if (auto* stack = dynamic_cast<OverlayStack*>(parent())) {
            if (auto owned = stack->take(*this)) retireBucket_->push_back(std::move(owned));
        }
    }
    dismissed.emit();
}

bool PopupMenu::towardChild(const PointerMoveEvent& e) const {
    if (!lastMove_) return false;
    RectF child{};
    openSubmenu_.invoke([&](PopupMenu& menu) { child = menu.bounds; });
    if (child.empty()) return false;
    // Intersect the segment from the last sample to each near corner at e.x.
    const auto from = *lastMove_;
    const float edge = child.x > from.x ? child.x : child.right();
    if (edge == from.x) return false;
    const float t = (e.x - from.x) / (edge - from.x);
    if (t <= 0 || t > 1) return false;
    const float top = from.y + t * (child.y - from.y);
    return e.y >= top && e.y <= top + t * child.height;
}

bool PopupMenu::ownsSubmenu(const Widget* target) const {
    bool found = false;
    openSubmenu_.invoke([&](const PopupMenu& child) {
        found = child.visible && (&child == target || child.ownsSubmenu(target));
    });
    return found;
}

void PopupMenu::fireDeferredHover(std::uint64_t generation, WeakRef<UiContext> ctx) {
    if (generation != hoverGeneration_) return;
    hoverTimer_ = 0;
    pendingIndex_ = kNoHighlight;
    const NodeId targetId = std::exchange(pendingRowId_, 0);
    syncRowsWithChildren();
    const size_t idx = findRowIndexById(rows_, targetId);
    // A modal or an unrelated popup may now cover the submenu chain.
    auto* stack = OverlayStack::ancestor(*this);
    if (idx == kNoHighlight || !interactive() || !stack || !ownsSubmenu(stack->top())) return;
    ctx.invoke([&](UiContext& live) {
        hoverItem(idx, live);
        if (live.window) live.window->requestFrame();
    });
}

void PopupMenu::deferHover(size_t i, UiContext& c) {
    const NodeId rowId = rowIdAt(rows_, i);
    if (hoverTimer_ && pendingIndex_ == i && pendingRowId_ == rowId) return;
    cancelHover(c.loop);
    pendingIndex_ = i;
    pendingRowId_ = rowId;
    hoverTimer_ = c.loop->addTimer(200, false, [self = WeakRef<PopupMenu>(*this),
                                               ctx = WeakRef<UiContext>(c), generation = hoverGeneration_] {
        self.invoke([&](PopupMenu& menu) { menu.fireDeferredHover(generation, ctx); });
    });
}

void PopupMenu::hoverItem(size_t i, UiContext& c) {
    cancelHover(c.loop);
    setHighlight(selectable(i) ? i : kNoHighlight);
    if (hasSubmenu(i))
        openSubmenu(i, c);
    else
        closeSubmenus(c);
}

void PopupMenu::scrollFromPointer(float y) {
    const detail::VerticalBar bar(inset(bounds, 1, 1), contentHeight_ - bounds.height, offset_);
    offset_ = bar.offsetAt(y, scrollGrab_);
    layoutItems();
}

bool PopupMenu::onMove(const PointerMoveEvent& e, UiContext& c) {
    syncRowsWithChildren();
    if (scrollGrab_ >= 0) {
        scrollFromPointer(e.y);
        return true;
    }
    keyboardCue_ = false;
    cancelAncestorHover(c);
    const auto i = itemAt(e.x, e.y);
    if (i == kNoHighlight) {
        lastMove_.reset();
        cancelHover(c.loop);
        return false;
    }
    const bool delay = c.loop && i != openIndex_ && towardChild(e);
    lastMove_ = e;
    if (delay) deferHover(i, c);
    else hoverItem(i, c);
    return true;
}

bool PopupMenu::handleScrollPointer(const PointerButtonEvent& e, UiContext& c) {
    const detail::VerticalBar bar(inset(bounds, 1, 1), contentHeight_ - bounds.height, offset_);
    if (!bar.pointer(e, scrollGrab_)) return false;
    cancelHover(c.loop);
    if (e.pressed) scrollFromPointer(e.y);
    return true;
}

bool PopupMenu::onPointer(const PointerButtonEvent& e, UiContext& c) {
    syncRowsWithChildren();
    if (handleScrollPointer(e, c)) return true;
    if (!e.pressed || e.button != MouseButton::Left || !openSubmenu_.alive()) return false;
    const auto i = itemAt(e.x, e.y);
    cancelHover(c.loop);
    if (isLeafItem(i)) {
        keyboardCue_ = false;
        setHighlight(i);
        chooseLeaf(i, c);
        return true;
    }
    if (hasSubmenu(i)) reopenSubmenuRow(i, c);
    else closeSubmenus(c);
    return true;
}

bool PopupMenu::onScroll(const ScrollEvent& e, UiContext& c) {
    if (!std::isfinite(e.deltaY)) return false;
    const auto next = std::clamp(offset_ + e.deltaY, 0.f, std::max(0.f, contentHeight_ - bounds.height));
    if (next == offset_) return true;
    cancelHover(c.loop);
    closeSubmenus(c);
    offset_ = next;
    layoutItems();
    requestFrame();
    return true;
}

ModalDialog::ModalDialog(std::string title)
    : FlexBox(Direction::Column), header_(emplace<FlexBox>(Direction::Row, 8.f)),
      heading(header_.emplace<Label>(title, 16.f)), body(addBody()), buttonBar(addFooter()) {
    role = SemanticRole::Dialog;
    accessibleName = std::move(title);
    states.focusable = false;
    focusVisual = FocusVisual::Never;
    preferred.width = 400;

    header_.insets = {16, 8, 10, 8};
    header_.align = Align::Center;
    header_.minSize.height = 44;
    header_.flexShrink = 0;
    heading.flexGrow = 1;
    heading.allowElide = true;
    closeButton_ = &header_.emplace<ToolButton>("", "Close");
    closeButton_->setMaskProvider("dialog/close", [](unsigned px) { return icons::render(icons::close, px); });
    closeButton_->preferred = {28, 28};
    closeButton_->minSize = {24, 24};
    closeButton_->flexShrink = 0;
    closeButton_->focusPolicy = FocusPolicy::KeyboardOnly;
    closeButton_->keep(closeButton_->clicked.connect(WeakRef<ModalDialog>(*this), &ModalDialog::reject));

    body.insets = {18, 16, 18, 16};
    body.flexGrow = 1;
    buttonBar.insets = {18, 12, 18, 14};
    buttonBar.flexShrink = 0;
    buttonBar.justify = Justify::End;
}

FlexBox& ModalDialog::addBody() {
    headerDivider_ = &emplace<Divider>();
    return emplace<FlexBox>(Direction::Column, 8.f);
}

FlexBox& ModalDialog::addFooter() {
    footerDivider_ = &emplace<Divider>();
    return emplace<FlexBox>(Direction::Row, 8.f);
}

std::optional<window::WindowDecorationMode> ModalDialog::hostFrameMode() const {
    if (parent()) {
        auto* stack = dynamic_cast<OverlayStack*>(parent());
        if (!stack || !stack->hostsWindowContent(*this)) return std::nullopt;
    }
    auto* ctx = contextPtr();
    return ctx && ctx->window ? ctx->window->decorationMode() : window::WindowDecorationMode::Client;
}

void ModalDialog::syncChrome() {
    const auto mode = hostFrameMode();
    header_.visible = !mode || mode == window::WindowDecorationMode::Client;
    headerDivider_->visible = mode == window::WindowDecorationMode::Client;
    closeButton_->visible = header_.visible && closable;
    closeButton_->semanticId = semanticId.empty() ? std::string{} : semanticId + "/close";
    const auto& actions = buttonBar.children();
    buttonBar.visible = std::any_of(actions.begin(), actions.end(),
                                    [](const auto& action) { return action->visible; });
    footerDivider_->visible = buttonBar.visible;
}

SizeF ModalDialog::measure(float w, float h) {
    syncChrome();
    const float boxW = sized({w, 0}).width;
    const float targetW = std::isfinite(w) ? std::min(w, boxW) : boxW;
    return FlexBox::measure(targetW, h);
}

void ModalDialog::arrange(RectF box) {
    syncChrome();
    FlexBox::arrange(box);
}

void ModalDialog::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceRaised, header_.visible ? c.surfaceRadius(12) : 0.f);
}

void ModalDialog::paintChildren(Painter& p, UiContext& c) {
    p.pushClip(c.physical(bounds), gfx::CornerRadii::uniform(header_.visible ? c.surfaceRadius(12) * c.scale : 0.f));
    const auto band = chrome::ChromePalette(c.theme).band;
    if (headerDivider_->visible) c.fill(p, header_.bounds, band);
    if (buttonBar.visible) c.fill(p, buttonBar.bounds, band);
    FlexBox::paintChildren(p, c);
    p.popClip();
}

void ModalDialog::paintForeground(Painter& p, UiContext& c) {
    if (header_.visible) c.outline(p, bounds, c.theme.border, c.surfaceRadius(12));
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
    : ConfirmDialog(std::move(title), std::move(message), std::move(confirm), ConfirmationKind::Standard) {}

ConfirmDialog::ConfirmDialog(std::string title, std::string message, std::string confirm,
                             ConfirmationKind kind)
    : ModalDialog(std::move(title)), kind_(kind) {
    body.emplace<Label>(std::move(message));
    auto& cancel = buttonBar.emplace<Button>("Cancel", ButtonVariant::Ghost);
    const bool destructive = kind == ConfirmationKind::Destructive;
    auto& ok = buttonBar.emplace<Button>(std::move(confirm),
                                         destructive ? ButtonVariant::Danger : ButtonVariant::Primary);
    if (destructive) initialFocus = WeakRef<Widget>(cancel);
    keep(cancel.clicked.connect(WeakRef<ConfirmDialog>(*this), &ConfirmDialog::reject));
    keep(ok.clicked.connect(WeakRef<ConfirmDialog>(*this), &ConfirmDialog::accept));
}

bool ConfirmDialog::onKey(const KeyEvent& e, UiContext& c) {
    // Focused buttons get the first chance to handle Return. Never accept a stray Return.
    if (kind_ == ConfirmationKind::Destructive && e.key == Key::Return) return true;
    return ModalDialog::onKey(e, c);
}
} // namespace nuski::ui
