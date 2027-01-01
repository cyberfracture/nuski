// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/preferences_dialog.h>

#include <nuski/core/unicode_norm.h>
#include <nuski/ui/icons.h>
#include <nuski/ui/scroll_area.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace nuski::dialogs {
using namespace ui;
namespace {

std::optional<int> decimal(std::string_view text) {
    int n{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, n);
    if (result.ec != std::errc{} || result.ptr != end) return {};
    return n;
}

bool compatible(const PreferenceField& field, const PreferenceValue& candidate) {
    if (candidate.index() != field.value.index()) return false;
    if (field.choices.empty()) return true;
    auto* index = std::get_if<int>(&candidate);
    return index && *index >= 0 && std::size_t(*index) < field.choices.size();
}

void checkField(const PreferenceField& field) {
    if (field.key.empty() || field.minimum > field.maximum || !compatible(field, field.value))
        throw std::invalid_argument("Invalid preference field: " + field.key);
    if (field.defaultValue.index() && !compatible(field, field.defaultValue))
        throw std::invalid_argument("Invalid preference default: " + field.key);
    if (!field.value.index() && !field.action.invoke)
        throw std::invalid_argument("Missing preference action: " + field.key);
}

std::string searchable(const PreferenceField& field, const std::string& group) {
    return core::caseFold(group + " " + field.key + " " + field.label + " " + field.unit + " " +
                          field.keywords + " " + field.hint + " " + field.action.caption);
}

class Sidebar final : public FlexBox {
public:
    Sidebar() : FlexBox(Direction::Column, 2, 6) { semanticId = "preferences/sections"; }

    SizeF measure(float width, float height) override {
        // Fit the viewport until page buttons need their own scroll area.
        const float minimum = 10 + 42 * float(children().size());
        return {width, std::isfinite(height) ? std::max(minimum, height) : minimum};
    }

    void paint(Painter& p, UiContext& ctx) override {
        ctx.surface(p, bounds, ctx.theme.surface, ctx.surfaceRadius(8), ctx.theme.border);
    }
};

class PageButton final : public Button {
public:
    explicit PageButton(const PreferencePage& page) : Button(page.title, ButtonVariant::Ghost) {
        semanticId = "preferences/page/" + page.title;
        role = SemanticRole::NavItem;
        preferred.height = 1;
        flexGrow = 1;
        if (!page.iconSvg.empty()) {
            setMaskProvider(semanticId + "/icon/" + std::to_string(nodeId()),
                            [svg = page.iconSvg](unsigned px) { return icons::render(svg, px); });
        }
    }

    void paint(Painter& p, UiContext& ctx) override {
        const auto& theme = ctx.theme;
        if (states.selected || hovered)
            ctx.fill(p, bounds, states.selected ? theme.selection : theme.surfaceHover, ctx.itemRadius(6));
        const float size = hasMask() ? std::clamp(bounds.height - 24, 16.f, 23.f) : 0;
        const float top = bounds.y + (bounds.height - 20 - size) * .5f;
        if (size > 0)
            mask()->draw(p, ctx, {bounds.x + (bounds.width - size) * .5f, top, size, size},
                         states.selected ? theme.onSelection : theme.textSecondary);
        textTruncated = ctx.text(p, {bounds.x, top + size, bounds.width, 20}, accessibleName,
                                 states.selected ? theme.onSelection : theme.text, 13, true, true,
                                 states.selected ? 600 : 400);
    }

    float offset{};
};

class FieldRow final : public FlexBox {
public:
    FieldRow(PreferencesDialog& dialog, PreferenceField field, const std::string& group,
             float fraction, bool table)
        : FlexBox(Direction::Column, 3), spec_(std::move(field)), staged_(spec_.value),
          labelFraction_(std::clamp(fraction, .15f, .8f)), index_(searchable(spec_, group)) {
        checkField(spec_);
        semanticId = "preferences/row/" + spec_.key;
        if (table) insets = {15, 3, 15, 3};
        auto& band = emplace<FlexBox>(Direction::Row, 8);
        band.align = Align::Center;
        if (!std::holds_alternative<bool>(spec_.value) || table) {
            label_ = &band.emplace<Label>(spec_.label);
            label_->wordWrap = true;
            label_->flexShrink = 0;
        }
        buildEditor(band);
        completeBand(dialog, band);
    }

    const std::string& key() const { return spec_.key; }
    Widget& editor() const { return *editor_; }
    bool dirty() const { return spec_.enabled && !matches(spec_.value); }
    bool needsSubmission() const { return spec_.enabled && !matches(staged_); }
    void stage(PreferenceValue value) { staged_ = std::move(value); }

    void acknowledge(const PreferenceValue& next) {
        if (!compatible(spec_, next)) return;
        PreferenceValue current;
        const bool unchanged = read(current).empty() && current == staged_;
        staged_ = spec_.value = next;
        if (unchanged && !matches(next)) set(next);
    }

    bool containsAll(const std::vector<std::string>& words) const {
        return std::all_of(words.begin(), words.end(), [this](const auto& word) {
            return index_.find(word) != std::string::npos;
        });
    }

    std::string read(PreferenceValue& result) const {
        if (toggle_) result = toggle_->states.checked;
        else if (list_) result = int(list_->currentIndex());
        else if (numeric()) {
            const auto value = parse();
            if (!value) return rangeError();
            result = *value;
        } else if (text_) result = text_->text();
        if (spec_.validate) return spec_.validate(result);
        return {};
    }

    void report(std::string message) {
        if (!issue_ && message.empty()) return;
        if (!issue_) {
            issue_ = &emplace<Label>("", 13);
            issue_->role = SemanticRole::Alert;
            issue_->wordWrap = true;
            issue_->semanticId = editor_->semanticId + "/error";
        }
        issue_->visible = !message.empty();
        issue_->accessibleName = std::move(message);
    }

    SizeF measure(float width, float height) override {
        if (label_) {
            const float available = std::max(0.f, width - insets.left - insets.right);
            label_->preferred.width = std::max(1.f, available * labelFraction_ - 8.f);
        }
        return FlexBox::measure(width, height);
    }

    void paint(Painter& p, UiContext& ctx) override {
        if (striped) ctx.fill(p, inset(bounds, 1, 0), ctx.theme.surfaceRaised);
        if (issue_ && issue_->visible)
            ctx.outline(p, inset(editor_->bounds, -1, -1), ctx.theme.danger,
                        ctx.fieldRadius(6, editor_->bounds.height), 2);
    }

    bool onKey(const KeyEvent& e, UiContext&) override {
        if (!numeric() || !text_->states.focused || !e.pressed || e.mods != window::ModNone) return false;
        if (e.key != Key::Up && e.key != Key::Down) return false;
        step(e.key);
        return true;
    }

    bool striped{};
    Signal<> edited;
    Signal<> escape;
    Signal<> confirm;

private:
    bool numeric() const { return text_ && std::holds_alternative<int>(spec_.value); }

    std::string format(const PreferenceValue& v) const {
        if (const auto* n = std::get_if<int>(&v))
            return spec_.formatInteger ? spec_.formatInteger(*n) : std::to_string(*n);
        return std::get<std::string>(v);
    }

    std::string rangeError() const {
        if (!spec_.integerError.empty()) return spec_.integerError;
        return "Enter a number from " + std::to_string(spec_.minimum) + " to " +
               std::to_string(spec_.maximum) + ".";
    }

    void step(Key key) {
        const auto n = parse();
        if (!n) return;
        if (key == Key::Up && *n < spec_.maximum) set(*n + 1);
        if (key == Key::Down && *n > spec_.minimum) set(*n - 1);
    }

    std::optional<int> parse() const {
        const auto& raw = text_->text();
        auto value = spec_.parseInteger ? spec_.parseInteger(raw) : decimal(raw);
        if (value && *value >= spec_.minimum && *value <= spec_.maximum) return value;
        return {};
    }

    bool matches(const PreferenceValue& v) const {
        if (toggle_) return toggle_->states.checked == std::get<bool>(v);
        if (list_) return list_->currentIndex() == std::size_t(std::get<int>(v));
        return !text_ || text_->text() == format(v);
    }

    void set(const PreferenceValue& v) {
        if (text_) text_->setText(format(v));
        else if (toggle_) toggle_->setChecked(std::get<bool>(v));
        else if (list_) list_->select(std::size_t(std::get<int>(v)));
    }

    void editedValue() {
        if (reset_) reset_->visible = spec_.enabled && !matches(spec_.defaultValue);
        edited.emit();
    }

    void completeBand(PreferencesDialog& dialog, FlexBox& band) {
        if (!spec_.unit.empty()) band.emplace<Label>(spec_.unit, 13, true);
        if (spec_.action.invoke) addAction(dialog, band);
        if (editor_->flexGrow == 0 && spec_.value.index()) band.emplace<Widget>().flexGrow = 1;
        editor_->semanticId = "preferences/" + spec_.key;
        editor_->states.enabled = spec_.enabled;
        if (spec_.value.index()) editor_->accessibleName = spec_.label;
        if (spec_.defaultValue.index()) addReset(band);
        if (!spec_.hint.empty()) emplace<Label>(spec_.hint, 13, true).wordWrap = true;
    }

    void buildEditor(FlexBox& band) {
        if (const auto* checked = std::get_if<bool>(&spec_.value)) {
            toggle_ = &band.emplace<CheckBox>(spec_.label, *checked);
            toggle_->showLabel = !label_;
            toggle_->preferred.width = label_ ? 26 : 1;
            toggle_->flexGrow = label_ ? 0 : 1;
            keep(toggle_->toggled.connect([this](bool) { editedValue(); }));
            editor_ = toggle_;
        } else if (!spec_.choices.empty()) {
            list_ = &band.emplace<ComboBox>(spec_.choices, std::size_t(std::get<int>(spec_.value)));
            list_->preferred.width = 236;
            keep(list_->changed.connect([this](std::size_t) { editedValue(); }));
            editor_ = list_;
        } else if (spec_.value.index()) {
            addText(band);
        } else {
            label_->flexGrow = 1;
            label_->flexShrink = 1;
        }
    }

    void addText(FlexBox& band) {
        if (spec_.multiline) text_ = &band.emplace<TextEdit>();
        else text_ = &band.emplace<LineEdit>();
        editor_ = text_;
        text_->passwordMode = spec_.secret;
        text_->sensitiveData = spec_.sensitive || spec_.secret;
        text_->clearable = !spec_.multiline && !numeric();
        text_->placeholder = spec_.placeholder;
        text_->preferred.width = numeric() ? 116 : 1;
        text_->flexGrow = numeric() ? 0 : 1;
        if (numeric()) text_->tooltip = rangeError();
        text_->setText(format(spec_.value));
        keep(text_->changed.connect([this](const auto&) { editedValue(); }));
        keep(text_->escapePressed.connect([this] { escape.emit(); }));
        if (!spec_.multiline) keep(text_->enterPressed.connect([this] { confirm.emit(); }));
    }

    void addAction(PreferencesDialog& dialog, FlexBox& band) {
        auto& button = band.emplace<Button>(spec_.action.caption, ButtonVariant::Outline);
        button.tooltip = spec_.action.tooltip;
        button.states.enabled = spec_.enabled;
        if (!editor_) editor_ = &button;
        else button.semanticId = "preferences/" + key() + "/" +
                                 (spec_.action.id.empty() ? "action" : spec_.action.id);
        keep(button.clicked.connect([this, &dialog] {
            context().invoke([&](UiContext& ctx) { spec_.action.invoke(dialog, *editor_, ctx); });
        }));
    }

    void addReset(FlexBox& band) {
        // Reserve a fixed slot so a reset button appearing never moves the input.
        auto& slot = band.emplace<FlexBox>();
        slot.preferred = {26, 26};
        slot.flexShrink = 0;
        reset_ = &slot.emplace<ToolButton>("", "Reset to default");
        reset_->preferred = slot.preferred;
        reset_->semanticId = editor_->semanticId + "/reset";
        reset_->accessibleName = "Reset " + spec_.label;
        reset_->setMaskProvider("preferences/reset", [](unsigned px) { return icons::render(icons::refresh, px); });
        reset_->visible = spec_.enabled && !matches(spec_.defaultValue);
        keep(reset_->clicked.connect([this] { set(spec_.defaultValue); }));
    }

    PreferenceField spec_;
    PreferenceValue staged_;
    float labelFraction_;
    std::string index_;
    Widget* editor_{};
    LineEdit* text_{};
    ComboBox* list_{};
    CheckBox* toggle_{};
    ToolButton* reset_{};
    Label* label_{};
    Label* issue_{};
};

class Section final : public FlexBox {
public:
    Section(PageButton& tab, const PreferenceGroup& spec)
        : FlexBox(Direction::Column, spec.tabular ? 0 : 3), page(tab), title_(spec.title),
          hint_(spec.hint), table_(spec.tabular), fraction_(std::clamp(spec.labelFraction, .15f, .8f)) {
        semanticId = "preferences/group/" + page.accessibleName + "/" + title_;
        if (table_) insets = {0, 33, 0, 1};
        else insets = {14, 34, 14, 11};
    }

    void filter(const std::vector<std::string>& terms, Widget*& first) {
        const bool searching = !terms.empty();
        accessibleName = searching ? page.accessibleName + "  /  " + title_ : title_;
        std::size_t count = 0;
        for (auto* row : rows) {
            row->visible = searching ? row->containsAll(terms) : page.states.selected;
            if (!row->visible) continue;
            row->striped = table_ && (count % 2 == 1);
            if (!first && row->editor().states.enabled) first = &row->editor();
            ++count;
        }
        visible = count != 0;
    }

    void paint(Painter& p, UiContext& ctx) override {
        const auto& theme = ctx.theme;
        ctx.surface(p, bounds, theme.surface, ctx.surfaceRadius(8), theme.border);
        auto heading = inset(bounds, 15, 0);
        heading.y += 6;
        heading.height = 22;
        if (table_) {
            const float width = heading.width * fraction_;
            auto column = heading;
            column.width = width;
            const bool filtered = accessibleName != title_;
            ctx.text(p, column, filtered ? page.accessibleName + "  /  Setting" : "Setting",
                     theme.textSecondary, 13, false, true, 600);
            column.x += width;
            column.width = heading.width - width;
            ctx.text(p, column, "Value", theme.textSecondary, 13, false, true, 600);
            return;
        }
        if (!hint_.empty()) {
            const auto width = std::min(heading.width * .48f, std::ceil(ctx.width(hint_, 13)) + 2);
            ctx.text(p, {heading.right() - width, heading.y, width, heading.height}, hint_,
                     theme.textSecondary, 13);
            heading.width -= width + 8;
        }
        ctx.text(p, heading, accessibleName, ensureContrast(theme.accent, theme.surface), 14, false, true, 600);
    }

    PageButton& page;
    std::vector<FieldRow*> rows;

private:
    std::string title_, hint_;
    bool table_;
    float fraction_;
};

void reveal(ScrollArea& area, RectF target) {
    const float above = target.y - area.bounds.y;
    const float below = target.bottom() - area.bounds.bottom();
    if (above < 0 || target.height > area.bounds.height) area.scrollTo(area.offset() + above - 6);
    else if (below > 0) area.scrollTo(area.offset() + below + 6);
}

std::vector<std::string> searchTerms(const std::string& input) {
    std::istringstream stream(core::caseFold(input));
    std::vector<std::string> terms;
    for (std::string word; stream >> word;) terms.push_back(std::move(word));
    return terms;
}

Button& command(FlexBox& bar, const char* caption, const char* key, ButtonVariant style) {
    auto& button = bar.emplace<Button>(caption, style);
    button.semanticId = std::string("preferences/") + key;
    button.minSize.width = 84;
    return button;
}
} // namespace

struct PreferencesDialog::State {
    explicit State(PreferencesDialog& dialog)
        : owner(dialog), tabs(dialog.body.emplace<ScrollArea>()), nav(tabs.emplace<Sidebar>()),
          viewport(dialog.body.emplace<ScrollArea>()), content(viewport.emplace<FlexBox>(Direction::Column, 11)),
          search(dialog.buttonBar.emplace<LineEdit>()), status(dialog.buttonBar.emplace<Label>("", 13, true)),
          ok(command(dialog.buttonBar, "OK", "save", ButtonVariant::Primary)),
          cancel(command(dialog.buttonBar, "Cancel", "cancel", ButtonVariant::Outline)),
          apply(command(dialog.buttonBar, "Apply", "apply", ButtonVariant::Tonal)) {
        tabs.preferred = {126, 1};
        tabs.flexShrink = 0;
        viewport.semanticId = "preferences/settings";
        viewport.preferred = {1, 1};
        viewport.flexGrow = 1;
        content.insets = {1, 1, 4, 1};
        status.semanticId = "preferences/status";
        status.flexGrow = 1;
        status.allowElide = true;
        search.semanticId = "preferences/find";
        search.placeholder = search.accessibleName = "Search settings";
        search.preferred.width = 244;
        search.clearable = true;
        search.setLeadingMask("preferences/search", [](unsigned px) { return icons::render(icons::search, px); });
        owner.initialFocus = WeakRef<Widget>(search);
    }

    void populate(std::vector<PreferencePage> pages, std::string_view initial) {
        for (auto& page : pages) {
            if (page.title.empty() || pageFor(page.title))
                throw std::invalid_argument("Page titles must be nonempty and unique");
            auto& tab = nav.emplace<PageButton>(page);
            buttons.push_back(&tab);
            tab.keep(tab.clicked.connect([this, &tab] { select(tab); }));
            for (auto& group : page.groups) addGroup(tab, group);
        }
        empty = &content.emplace<Label>("No settings found. Try a different search.", 14, true);
        empty->semanticId = "preferences/empty";
        active = pageFor(initial);
        if (!active && !buttons.empty()) active = buttons.front();
        tabs.visible = active != nullptr;
        owner.keep(search.changed.connect([this](const auto&) { filter(); }));
        owner.keep(search.escapePressed.connect([this] { escape(); }));
        owner.keep(search.enterPressed.connect([this] { focus(first); }));
        owner.keep(ok.clicked.connect([this] { submit(true); }));
        owner.keep(apply.clicked.connect([this] { submit(false); }));
        owner.keep(cancel.clicked.connect([this] { owner.reject(); }));
        filter();
        refresh();
    }

    void addGroup(PageButton& tab, PreferenceGroup& group) {
        auto& section = content.emplace<Section>(tab, group);
        sections.push_back(&section);
        for (auto& spec : group.fields) {
            auto& row = section.emplace<FieldRow>(owner, std::move(spec), tab.accessibleName + " " + group.title,
                                                  group.labelFraction, group.tabular);
            if (!fields.emplace(row.key(), &row).second)
                throw std::invalid_argument("Duplicate preference key: " + row.key());
            section.rows.push_back(&row);
            rows.push_back(&row);
            row.keep(row.edited.connect([this, &row] {
                if (invalid == &row) clearError();
                refresh();
            }));
            row.keep(row.escape.connect([this] { escape(); }));
            row.keep(row.confirm.connect([this] { submit(true); }));
        }
    }

    void focus(Widget* target) {
        if (target) owner.context().invoke([target](UiContext& ctx) { ctx.focus(target); });
    }

    void escape() {
        if (search.text().empty()) return owner.reject();
        search.setText({});
        focus(&search);
    }

    void submit(bool close) {
        const auto changes = owner.stageChanges();
        if (changes) owner.submitted.emit(*changes, close);
    }

    void refresh() {
        const auto count = std::count_if(rows.begin(), rows.end(), [](auto* row) { return row->dirty(); });
        apply.states.enabled = count > 0;
        status.accessibleName.clear();
        if (count > 0) status.accessibleName = std::to_string(count) + (count == 1 ? " change" : " changes");
        owner.requestFrame();
    }

    PageButton* pageFor(std::string_view name) const {
        for (auto* button : buttons)
            if (button->accessibleName == name) return button;
        return nullptr;
    }

    void rememberScroll() {
        if (active && !searching && !restore) active->offset = viewport.offset();
    }

    void select(PageButton& page) {
        rememberScroll();
        const bool changed = active != &page;
        active = &page;
        restore = page.offset;
        if (search.text().empty()) filter();
        else search.setText({});
        if (changed) owner.pageChanged.emit(page.accessibleName);
    }

    void filter() {
        rememberScroll();
        const auto terms = searchTerms(search.text());
        searching = !terms.empty();
        restore = searching || !active ? 0.f : active->offset;
        for (auto* button : buttons) button->states.selected = !searching && button == active;
        first = nullptr;
        for (auto* section : sections) section->filter(terms, first);
        empty->visible = std::none_of(sections.begin(), sections.end(), [](auto* group) { return group->visible; });
        owner.requestFrame();
    }

    void clearError() {
        if (invalid) invalid->report({});
        invalid = nullptr;
    }

    void report(FieldRow& row, std::string message) {
        clearError();
        invalid = &row;
        if (!row.visible) select(static_cast<Section&>(*row.parent()).page);
        row.report(std::move(message));
        lastFocus = 0;
        focus(&row.editor());
        owner.requestFrame();
    }

    void restoreFocus(UiContext* ctx) {
        if (restore) {
            viewport.scrollTo(*restore);
            restore.reset();
            if (active && !searching) reveal(tabs, active->bounds);
        }
        if (ctx) follow(ctx->focused());
    }

    void follow(Widget* focused) {
        const auto id = focused ? focused->nodeId() : NodeId{};
        if (id == lastFocus) return;
        lastFocus = id;
        if (!focused) return;
        if (focused->within(nav)) reveal(tabs, focused->bounds);
        if (!focused->within(content)) return;
        auto* ancestor = focused;
        while (ancestor != &content && !dynamic_cast<FieldRow*>(ancestor)) ancestor = ancestor->parent();
        reveal(viewport, ancestor == &content ? focused->bounds : ancestor->bounds);
    }

    bool navigate(const KeyEvent& event, UiContext& ctx) {
        if (event.key != Key::Up && event.key != Key::Down) return false;
        if (!active || !ctx.focused() || !ctx.focused()->within(nav)) return false;
        const auto i = std::size_t(std::find(buttons.begin(), buttons.end(), active) - buttons.begin());
        const auto step = event.key == Key::Down ? 1 : buttons.size() - 1;
        select(*buttons[(i + step) % buttons.size()]);
        focus(active);
        return true;
    }

    PreferencesDialog& owner;
    ScrollArea& tabs;
    Sidebar& nav;
    ScrollArea& viewport;
    FlexBox& content;
    LineEdit& search;
    Label& status;
    Button &ok, &cancel, &apply;
    Label* empty{};
    PageButton* active{};
    std::vector<PageButton*> buttons;
    std::vector<Section*> sections;
    std::vector<FieldRow*> rows;
    std::unordered_map<std::string, FieldRow*> fields;
    FieldRow* invalid{};
    Widget* first{};
    bool searching{};
    std::optional<float> restore;
    NodeId lastFocus{};
};

PreferencesDialog::PreferencesDialog(std::vector<PreferencePage> pages, std::string initialPage, std::string title)
    : ModalDialog(std::move(title)), state_(std::make_unique<State>(*this)) {
    semanticId = "preferences";
    preferred = {924, 666};
    body.direction = Direction::Row;
    body.gap = 12;
    body.insets = {14, 6, 12, 12};
    buttonBar.align = Align::Center;
    state_->populate(std::move(pages), initialPage);
}

PreferencesDialog::~PreferencesDialog() = default;

std::string PreferencesDialog::currentPage() const {
    return state_->active ? state_->active->accessibleName : std::string{};
}

bool PreferencesDialog::selectPage(std::string_view title) {
    auto* page = state_->pageFor(title);
    if (page) state_->select(*page);
    return page != nullptr;
}

bool PreferencesDialog::dirty() const { return state_->apply.states.enabled; }

std::optional<PreferenceChanges> PreferencesDialog::stageChanges(std::string_view keyPrefix) {
    PreferenceChanges changes;
    for (auto* row : state_->rows) {
        if (!row->key().starts_with(keyPrefix) || !row->needsSubmission()) continue;
        PreferenceValue value;
        if (auto message = row->read(value); !message.empty()) {
            state_->report(*row, std::move(message));
            return {};
        }
        changes.push_back({row->key(), std::move(value)});
    }
    // Commit the staging snapshot only after every participating editor validates.
    for (const auto& change : changes) state_->fields.at(change.key)->stage(change.value);
    return changes;
}

void PreferencesDialog::acknowledge(const PreferenceChanges& saved) {
    state_->clearError();
    for (const auto& change : saved) {
        const auto it = state_->fields.find(change.key);
        if (it != state_->fields.end()) it->second->acknowledge(change.value);
    }
    state_->refresh();
}

bool PreferencesDialog::showError(std::string_view key, std::string message) {
    auto it = state_->fields.find(std::string(key));
    if (it == state_->fields.end()) return false;
    state_->report(*it->second, std::move(message));
    return true;
}

void PreferencesDialog::arrange(gfx::RectF box) {
    ModalDialog::arrange(box);
    state_->restoreFocus(contextPtr());
}

bool PreferencesDialog::onKey(const KeyEvent& event, UiContext& ctx) {
    if (!event.pressed) return false;
    if (event.key == Key::Escape) state_->escape();
    else if (event.key == Key::Return) state_->submit(true);
    else if (event.key == Key::F && event.mods == window::ModCtrl) {
        ctx.focus(&state_->search);
        state_->search.select(0, state_->search.text().size());
    } else return state_->navigate(event, ctx);
    return true;
}
} // namespace nuski::dialogs
