// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/kit.h>

namespace nuski::ui {
namespace {
FlexBox& heading(Widget& parent, std::string title, std::string description, float size) {
    auto& labels = parent.emplace<FlexBox>(Direction::Column, 2.f);
    labels.flexGrow = 1;
    labels.emplace<Label>(std::move(title), size);
    if (!description.empty()) labels.emplace<Label>(std::move(description), 13.f, true);
    return labels;
}

class RailItem final : public Button {
public:
    RailItem(std::string title, std::string icon, std::string badge, std::string caption)
        : Button(std::move(title), ButtonVariant::Ghost), icon(std::move(icon)), badge(std::move(badge)),
          caption(std::move(caption)) {
        role = SemanticRole::NavItem;
        allowElide = true;
    }
    std::string icon, badge, caption;
    IconMask mask;
    bool compact{}, dirty{};
    void setCompactMode(bool isCompact) {
        compact = isCompact;
        preferred.height = compact ? 44.f : caption.empty() ? 42.f : 54.f;
        tooltip = isCompact ? accessibleName : "";
    }
    void paint(Painter& p, UiContext& c) override {
        paintBackground(p, c, 7);
        auto color = foreground(c);
        float cx = bounds.x + (compact ? bounds.width / 2 : 22);
        float cy = bounds.y + bounds.height / 2;
        if (!mask.draw(p, c, {cx - 10, cy - 10, 20, 20}, color))
            c.text(p, {cx - 18, bounds.y, 36, bounds.height}, icon, color, 16, true);
        if (!compact) paintLabels(p, c, color);
        if (dirty) c.fill(p, {bounds.right() - 13, cy - 3.5f, 7, 7}, c.theme.accent, c.pillRadius(7));
        if (badge.empty()) return;
        RectF pill{bounds.right() - (dirty ? 44 : 30), cy - 10, 26, 20};
        if (compact) pill = {bounds.right() - 18, bounds.y, 18, 16};
        c.fill(p, pill, c.theme.info, c.pillRadius(pill.height));
        c.text(p, pill, badge, c.theme.onInfo, 11, true);
    }

private:
    void paintLabels(Painter& p, UiContext& c, Color color) {
        const float reserve = (badge.empty() ? 0.f : 32.f) + (dirty ? 14.f : 0.f);
        RectF label{bounds.x + 44, bounds.y, std::max(0.f, bounds.width - 50.f - reserve), bounds.height};
        if (!caption.empty()) {
            label.y += (label.height - 38) / 2;
            label.height = 20;
        }
        textTruncated = c.text(p, label, accessibleName, color);
        if (caption.empty()) return;
        label.y += 20;
        label.height = 18;
        textTruncated |= c.text(p, label, caption, c.theme.textSecondary, 12);
    }
};

class BackButton final : public ToolButton {
public:
    explicit BackButton(std::string tip) : ToolButton("", std::move(tip)) {}
    void paint(Painter& p, UiContext& c) override {
        paintBackground(p, c, 6);
        const auto r = c.physical(inset(bounds, 9, 9));
        const auto col = UiContext::rgba(foreground(c));
        const float sw = std::max(1.0f, 1.1f * c.scale);
        const float midY = r.y + r.height * 0.5f;
        const float tipX = r.x + r.width * 0.22f;
        const float arm = r.height * 0.28f;
        p.drawCapsule({tipX, midY}, {r.right() - r.width * 0.16f, midY}, sw, col);
        p.drawCapsule({tipX + arm, midY - arm}, {tipX, midY}, sw, col);
        p.drawCapsule({tipX + arm, midY + arm}, {tipX, midY}, sw, col);
    }
};

class SaveStatusLabel final : public Label {
public:
    SaveStatusLabel(std::string text) : Label(std::move(text), 13, true) {}
    bool showDot{};
    SizeF measure(float w, float h) override {
        auto size = Label::measure(w, h);
        if (showDot && !accessibleName.empty()) size.width += 13;
        return size;
    }
    void paint(Painter& p, UiContext& c) override {
        auto box = bounds;
        if (showDot && !accessibleName.empty()) {
            c.fill(p, {box.x, box.y + (box.height - 7) * 0.5f, 7, 7}, c.theme.accent, c.pillRadius(7));
            box.x += 13;
            box.width = std::max(0.f, box.width - 13);
        }
        textTruncated = c.text(p, box, accessibleName, c.theme.textSecondary, fontSize);
    }
};

RailItem* railItem(NavRail& rail, std::string_view key) {
    for (auto& child : rail.children()) {
        auto* item = dynamic_cast<RailItem*>(child.get());
        if (item && item->value == key) return item;
    }
    return nullptr;
}
} // namespace

SectionCard::SectionCard(std::string title, std::string subtitle, std::unique_ptr<Widget> action)
    : FlexBox(Direction::Column, 8, 10), header(emplace<FlexBox>(Direction::Row, 8.f)),
      body(emplace<FlexBox>(Direction::Column, 6.f)) {
    accessibleName = title;
    header.align = Align::Center;
    if (title.empty() && subtitle.empty() && !action) {
        header.visible = false;
        return;
    }
    heading(header, std::move(title), std::move(subtitle), 15);
    if (action) header.add(std::move(action)).flexShrink = 0;
}

Widget& SectionCard::addRow(std::unique_ptr<Widget> row, bool divider) {
    if (divider && !body.children().empty()) body.emplace<Divider>();
    return body.add(std::move(row));
}

void SectionCard::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surface, c.surfaceRadius(10));
    c.outline(p, bounds, c.theme.border, c.surfaceRadius(10));
}

SettingRow::SettingRow(std::string title, std::string description, std::unique_ptr<Widget> control)
    : FlexBox(Direction::Row, 12, 4), trailing(addControl(title, description, std::move(control))) {
}

Widget& SettingRow::addControl(std::string title, std::string description, std::unique_ptr<Widget> control) {
    accessibleName = title;
    align = Align::Center;
    heading(*this, title, std::move(description), 14);
    auto& item = add(std::move(control));
    item.flexShrink = 0;
    if (item.accessibleName.empty()) item.accessibleName = std::move(title);
    return item;
}

PageHeader::PageHeader(std::string title, std::string subtitle, bool showBack)
    : FlexBox(Direction::Row, 12), back(emplace<BackButton>("Back")),
      actions(addActions(title, subtitle)) {
    align = Align::Center;
    back.visible = showBack;
    back.flexShrink = 0;
    keep(back.clicked.connect([this] { backRequested.emit(); }));
}

FlexBox& PageHeader::addActions(std::string title, std::string subtitle) {
    accessibleName = title;
    heading(*this, std::move(title), std::move(subtitle), 20);
    auto& bar = emplace<FlexBox>(Direction::Row, 6.f);
    bar.flexShrink = 0;
    return bar;
}

NavRail::NavRail(bool compact) : FlexBox(Direction::Column, 6, 8), compact_(compact) {
    setCompact(compact);
}
Button& NavRail::addItem(std::string key, std::string title, std::string icon, std::string badge,
                         std::string caption) {
    auto& item = emplace<RailItem>(std::move(title), std::move(icon), std::move(badge), std::move(caption));
    item.setCompactMode(compact_);
    item.value = key;
    item.semanticId = semanticId + "/" + key;
    item.keep(item.clicked.connect(WeakRef<NavRail>(*this), [key](NavRail& rail) { rail.select(key); }));
    return item;
}

void NavRail::setCompact(bool compact) {
    compact_ = compact;
    preferred.width = compact ? 64.f : 210.f;
    for (auto& child : children())
        if (auto item = dynamic_cast<RailItem*>(child.get())) item->setCompactMode(compact);
}

void NavRail::setBadge(std::string_view key, std::string badge) {
    if (auto* item = railItem(*this, key)) item->badge = std::move(badge);
}

void NavRail::setItemMask(std::string_view key, std::string baseKey, IconMask::Provider provider) {
    if (auto* item = railItem(*this, key)) item->mask.setProvider(std::move(baseKey), std::move(provider));
}

void NavRail::setDirty(std::string_view key, bool dirty) {
    if (auto* item = railItem(*this, key)) item->dirty = dirty;
}

void NavRail::select(std::string key) {
    for (auto& child : children())
        child->states.selected = child->value == key;
    value = std::move(key);
    selected.emit(value);
}

void NavRail::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceSunken);
}

SaveBar::SaveBar(std::string message)
    : FlexBox(Direction::Row, 8, 7),
      message_(&emplace<SaveStatusLabel>(std::move(message))),
      actions(emplace<FlexBox>(Direction::Row, 6.f)),
      discard_(&emplace<Button>("Discard", ButtonVariant::Ghost)),
      save_(&emplace<Button>("Save", ButtonVariant::Primary)) {
    align = Align::Center;
    message_->flexGrow = 1;
    message_->allowElide = true;
    actions.flexShrink = 0;
    discard_->flexShrink = 0;
    save_->flexShrink = 0;
    keep(discard_->clicked.connect([this] { discardRequested.emit(); }));
    keep(save_->clicked.connect([this] { saveRequested.emit(); }));
    setDirty(false);
}

Button& SaveBar::discardButton() {
    return *discard_;
}

Button& SaveBar::saveButton() {
    return *save_;
}

void SaveBar::setMessage(std::string message) {
    if (message_) message_->accessibleName = std::move(message);
}

void SaveBar::setDirty(bool dirty) {
    visible = alwaysVisible || dirty;
    if (auto* status = dynamic_cast<SaveStatusLabel*>(message_)) status->showDot = dirty;
    if (discard_) discard_->states.enabled = dirty;
    if (save_) save_->states.enabled = dirty;
    value = dirty ? "dirty" : "clean";
}
void SaveBar::paint(Painter& p, UiContext& c) {
    if (alwaysVisible) {
        c.fill(p, bounds, c.theme.surfaceRaised);
        c.fill(p, {bounds.x, bounds.y, bounds.width, 1}, c.theme.divider);
        return;
    }
    c.fill(p, bounds, c.theme.surfaceRaised, c.surfaceRadius(8));
    c.outline(p, bounds, c.theme.border, c.surfaceRadius(8));
}

ResponsiveController::ResponsiveController(float standard, float wide) : standard_(standard), wide_(wide) {
    if (wide <= standard) throw std::invalid_argument("breakpoints must increase");
}
ResponsiveController::Mode ResponsiveController::update(float width) {
    auto next = width < standard_ ? Mode::Compact : width < wide_ ? Mode::Standard : Mode::Wide;
    if (!initialized_ || next != mode_) {
        initialized_ = true;
        mode_ = next;
        changed.emit(mode_);
    }
    return mode_;
}
} // namespace nuski::ui
