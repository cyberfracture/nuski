#include <nuski/ui/kit.h>

namespace nuski::ui {
namespace {
FlexBox& heading(Widget& parent, std::string title, std::string description, float size) {
    auto& labels = parent.emplace<FlexBox>(Direction::Column, 2);
    labels.flexGrow = 1;
    labels.emplace<Label>(std::move(title), size);
    if (!description.empty()) labels.emplace<Label>(std::move(description), 13, true);
    return labels;
}

class RailItem final : public Button {
public:
    RailItem(std::string title, std::string icon, std::string badge)
        : Button(std::move(title), ButtonVariant::Ghost), icon(std::move(icon)), badge(std::move(badge)) {
        role = SemanticRole::NavItem;
        preferred.height = 40;
        tooltip = accessibleName;
    }
    std::string icon, badge;
    bool compact{};
    void paint(Painter& p, UiContext& c) override {
        c.fill(p, bounds, background(c), 7);
        auto color = foreground(c);
        c.text(p, {bounds.x, bounds.y, 40, bounds.height}, icon, color, 16, true);
        float reserve = badge.empty() ? 0 : 32;
        if (!compact)
            textTruncated = c.text(p, {bounds.x + 40, bounds.y, bounds.width - 46 - reserve, bounds.height},
                                   accessibleName, color);
        if (badge.empty()) return;
        RectF pill{bounds.right() - 30, bounds.y + (bounds.height - 20) / 2, 26, 20};
        if (compact) pill = {bounds.right() - 18, bounds.y, 18, 16};
        c.fill(p, pill, c.theme.info, 10);
        c.text(p, pill, badge, c.theme.onInfo, 11, true);
    }
};
} // namespace

SectionCard::SectionCard(std::string title, std::string subtitle, std::unique_ptr<Widget> action)
    : FlexBox(Direction::Column, 12, 14), header(emplace<FlexBox>(Direction::Row, 10)),
      body(emplace<FlexBox>(Direction::Column, 8)) {
    accessibleName = title;
    header.align = Align::Center;
    heading(header, std::move(title), std::move(subtitle), 17);
    if (action) header.add(std::move(action)).flexShrink = 0;
}

Widget& SectionCard::addRow(std::unique_ptr<Widget> row, bool divider) {
    if (divider && !body.children().empty()) body.emplace<Divider>();
    return body.add(std::move(row));
}

void SectionCard::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surface, 10);
    c.outline(p, bounds, c.theme.border, 10);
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
    : FlexBox(Direction::Row, 12), back(emplace<ToolButton>("←", "Back")),
      actions(addActions(title, subtitle)) {
    align = Align::Center;
    back.visible = showBack;
    back.flexShrink = 0;
    keep(back.clicked.connect([this] { backRequested.emit(); }));
}

FlexBox& PageHeader::addActions(std::string title, std::string subtitle) {
    accessibleName = title;
    heading(*this, std::move(title), std::move(subtitle), 22);
    auto& bar = emplace<FlexBox>(Direction::Row, 8);
    bar.flexShrink = 0;
    return bar;
}

NavRail::NavRail(bool compact) : FlexBox(Direction::Column, 6, 8), compact_(compact) {
    setCompact(compact);
}
Button& NavRail::addItem(std::string key, std::string title, std::string icon, std::string badge) {
    auto& item = emplace<RailItem>(std::move(title), std::move(icon), std::move(badge));
    item.compact = compact_;
    item.value = key;
    item.semanticId = semanticId + "/" + key;
    item.keep(item.clicked.connect(WeakRef<NavRail>(*this), [key](NavRail& rail) { rail.select(key); }));
    return item;
}

void NavRail::setCompact(bool compact) {
    compact_ = compact;
    preferred.width = compact ? 64 : 210;
    for (auto& child : children())
        if (auto item = dynamic_cast<RailItem*>(child.get())) item->compact = compact;
}

void NavRail::setBadge(std::string_view key, std::string badge) {
    for (auto& child : children()) {
        auto* item = dynamic_cast<RailItem*>(child.get());
        if (item && item->value == key) {
            item->badge = std::move(badge);
            return;
        }
    }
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

SaveBar::SaveBar(std::string message) : FlexBox(Direction::Row, 8, 10) {
    align = Align::Center;
    emplace<Label>(std::move(message)).flexGrow = 1;
    auto& discard = emplace<Button>("Discard", ButtonVariant::Ghost);
    auto& save = emplace<Button>("Save", ButtonVariant::Primary);
    keep(discard.clicked.connect([this] { discardRequested.emit(); }));
    keep(save.clicked.connect([this] { saveRequested.emit(); }));
    setDirty(false);
}

void SaveBar::setDirty(bool dirty) {
    visible = dirty;
    value = dirty ? "dirty" : "clean";
}
void SaveBar::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceRaised, 8);
    c.outline(p, bounds, c.theme.border, 8);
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
