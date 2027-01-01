// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/appearance_gallery.h>
#include "appearance_font.h"
#include <nuski/dialogs/color_picker_dialog.h>
#include <nuski/dialogs/font_picker_dialog.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/scroll_area.h>
#include <nuski/ui/text_controls.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace nuski::appearance {
namespace {
using namespace ui;
using gfx::RectF;
using gfx::Painter;
using std::string;
using std::to_string;
using Variant = ButtonVariant;

string slug(std::string_view s) {
    string id;
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) id += c;
    }
    return id;
}

template<class F>
Button& action(Widget& parent, string id, string title, F fn, Variant variant = Variant::Tonal) {
    auto& b = parent.emplace<Button>(std::move(title), variant);
    b.semanticId = std::move(id);
    b.keep(b.clicked.connect(std::move(fn)));
    return b;
}

void sampleText(Painter& p, UiContext& c, RectF r, const Scheme& s) {
    c.fill(p, r, s.paper, 4);
    const float line = std::max(1.f, r.height * .078f);
    const float x = r.x + 8;
    const float w = std::max(0.f, r.width - 16);
    c.fill(p, {x, r.y + r.height * .2f, w * .43f, line}, s.accent, 2);
    c.fill(p, {x, r.y + r.height * .45f, w * .8f, line}, s.body, 2);
    c.fill(p, {x, r.y + r.height * .7f, w * .62f, line}, s.muted, 2);
}

class Sample final : public Button {
    const GalleryOptions& options;
public:
    Scheme palette;
    Sample(const GalleryOptions& opts, const Scheme& s) : Button(s.name), options(opts), palette(s) {
        focusPolicy = FocusPolicy::None;
        semanticId = "theme/" + s.id;
        tooltip = s.name + (s.dark ? " · Dark" : " · Light");
    }
    void paint(Painter& p, UiContext& c) override {
        const auto& s = palette;
        auto border = states.selected ? c.theme.accent : hovered ? c.theme.text : c.theme.border;
        c.surface(p, bounds, s.top, c.itemRadius(8), border, states.selected ? 2 : 1);
        const float label = std::min(29.f, bounds.height);
        if (bounds.height > 44 && bounds.width > 36) {
            RectF r{bounds.x + 6, bounds.y + 6, bounds.width - 12, bounds.height - label - 6};
            if (options.sample) options.sample(p, c, r, s);
            else sampleText(p, c, r, s);
        }
        const auto y = bounds.bottom() - label;
        c.fill(p, {bounds.x + 10, y + label / 2 - 4, 8, 8}, s.accent, 4);
        c.text(p, {bounds.x + 25, y, bounds.width - 31, label}, s.name, s.fg, 13);
    }
};

class Palettes final : public Widget {
    std::vector<Sample*> all, matches;
    // Query the desktop once per gallery. Only color changes alter the previews.
    const ThemeTokens system = resolve("system").tokens;
    std::optional<std::map<std::string, Color>> overrides;
    std::array<Button*, 3> filter{};
    Button *prev, *next;
    int mode = 0, columns = 4, rows = 3, page = 0, chosen = 0;
    std::function<void(string)> picked;

    int count() const { return int(matches.size()); }
    int capacity() const { return rows * columns; }
    int pages() const { return std::max(1, (count() + capacity() - 1) / capacity()); }
    void browse(int offset) {
        page = std::clamp(page + offset, 0, pages() - 1);
        arrange(bounds);
        requestFrame();
    }
    void update() {
        matches.clear();
        chosen = -1;
        for (Sample* s : all) {
            s->visible = false;
            if (mode && s->palette.dark != (mode == 1)) continue;
            if (s->states.selected) chosen = count();
            matches.push_back(s);
        }
        page = std::max(0, chosen) / capacity();
        for (int i = 0; i < 3; ++i) {
            filter[i]->states.selected = mode == i;
            filter[i]->variant = mode == i ? Variant::Tonal : Variant::Ghost;
        }
        arrange(bounds);
        requestFrame();
    }
    void choose(const Sample& item) {
        if (auto* c = contextPtr()) c->focus(this);
        picked(item.palette.id);
    }
    void layoutButtons(const RectF& box) {
        const float step = std::clamp((box.width - 112) / 5, 22.f, 72.f);
        for (int i = 0; i < 3; ++i)
            filter[i]->arrange({box.x + i * step, box.y, step - 2, 30});
        prev->arrange({box.right() - step * 2 - 64, box.y, step, 30});
        next->arrange({box.right() - step, box.y, step, 30});
        prev->states.enabled = page > 0;
        next->states.enabled = page + 1 < pages();
    }
    std::optional<int> destination(window::Key k, int current) const {
        using window::Key;
        switch (k) {
        case Key::Left: return current - 1;
        case Key::Right: return current + 1;
        case Key::Up: return current - columns;
        case Key::Down: return current + columns;
        case Key::Home: return 0;
        case Key::End: return count() - 1;
        case Key::PageUp: return current - capacity();
        case Key::PageDown: return current + capacity();
        default: return {};
        }
    }
public:
    Palettes(const GalleryOptions& options, std::function<void(string)> callback)
        : Widget(SemanticRole::List, "Themes"), picked(std::move(callback)) {
        semanticId = "themes/grid";
        states.focusable = true;
        focusVisual = FocusVisual::Never;
        int i = 0;
        for (auto title : {"All", "Dark", "Light"}) {
            filter[i] = &action(*this, "themes/" + slug(title), title,
                                [this, i] { mode = i; update(); });
            ++i;
        }
        prev = &action(*this, "themes/prev", "Back", [this] { browse(-1); });
        next = &action(*this, "themes/next", "Next", [this] { browse(1); });
        for (const Scheme& s : catalog()) {
            auto& item = emplace<Sample>(options, s);
            item.keep(item.clicked.connect([this, &item] { choose(item); }));
            all.push_back(&item);
        }
    }
    const Scheme& display(const Look& look, bool clearFilter) {
        if (clearFilter) mode = 0;
        const bool recolor = !overrides || *overrides != look.colors;
        if (recolor) overrides = look.colors;
        Look trial = look;
        auto* selected = all.front();
        for (auto* s : all) {
            trial.theme = s->palette.id;
            if (recolor) s->palette = resolve(trial, &system);
            s->states.selected = trial.theme == look.theme;
            if (s->states.selected) selected = s;
        }
        accessibleName = "Themes, " + selected->palette.name;
        update();
        return selected->palette;
    }
    void arrange(RectF rect) override {
        setBounds(rect);
        const int oldSize = capacity();
        columns = std::clamp(int((rect.width + 155) / 200), 2, 4);
        rows = std::clamp(int((rect.height - 14) / 100), 1, 3);
        if (oldSize != capacity()) page = std::max(chosen, 0) / capacity();
        layoutButtons(rect);
        const float dx = (rect.width + 10) / columns, dy = (rect.height - 32) / rows;
        for (int i = 0; i < count(); ++i) {
            int pos = i - page * capacity();
            auto& item = *matches[i];
            item.visible = pos >= 0 && pos < capacity();
            if (item.visible)
                item.arrange({rect.x + dx * (pos % columns), rect.y + 42 + dy * (pos / columns),
                              std::max(0.f, dx - 10), std::max(0.f, dy - 10)});
        }
    }
    void paint(Painter& p, UiContext& c) override {
        c.text(p, {prev->bounds.right(), bounds.y, 64, 30}, to_string(page + 1) + " / " + to_string(pages()),
               c.theme.textSecondary, 13, true);
        if (bounds.width > 528)
            c.text(p, {bounds.x + 222, bounds.y, bounds.width - 434, 30}, to_string(count()) + " themes",
                   c.theme.textSecondary, 12);
        if (matches.empty()) c.text(p, bounds, "Choose All to see every theme.", c.theme.textSecondary, 14, true);
    }
    bool onKey(const KeyEvent& e, UiContext&) override {
        if (!e.pressed || e.mods || matches.empty()) return false;
        const int current = chosen < 0 || chosen / capacity() != page ? page * capacity() : chosen;
        auto i = destination(e.key, current);
        if (!i) return false;
        choose(*matches[std::clamp(*i, 0, count() - 1)]);
        return true;
    }
    bool canConsumeScroll(float, float dy) const override { return dy != 0; }
    bool onScroll(const window::ScrollEvent& e, UiContext&) override {
        if (!e.deltaY) return false;
        browse(e.deltaY > 0 ? 1 : -1);
        return true;
    }
};

// Each section can wrap independently. Use the same calculation for the viewport
// and its scroll extent so that every control is reachable on a short display.
class Page final : public Widget {
    struct Row {
        Label* label;
        float minimum;
        int limit;
        std::vector<Widget*> fields;
    };
    std::vector<Row> groups;
    float layout(float width, bool commit) {
        float y = bounds.y;
        constexpr float gap = 8;
        for (auto& r : groups) {
            if (commit) r.label->arrange({bounds.x, y, width, 24});
            y += 28;
            const int n = int(r.fields.size());
            int columns = std::clamp(int((width + gap) / (r.minimum + gap)), 1, r.limit);
            for (int start = 0; start < n; start += columns) {
                const int count = std::min(n - start, columns);
                const float cell = (width + gap) / count;
                if (commit)
                    for (int j = 0; j < count; ++j)
                        r.fields[start + j]->arrange({bounds.x + j * cell, y, cell - gap, 36});
                y += 44;
            }
            y += 4;
        }
        if (commit) note.arrange({bounds.x, y, width, 30});
        return y - bounds.y + 30;
    }
public:
    Label& note = emplace<Label>("", 12, true);
    void section(string title, int limit, float minimum = 120.f) {
        groups.push_back({&emplace<Label>(std::move(title), 13, true), minimum, limit, {}});
    }
    template<class T, class... Args>
    T& field(string id, Args&&... args) {
        auto& w = emplace<T>(std::forward<Args>(args)...);
        w.semanticId = "appearance/" + id;
        groups.back().fields.push_back(&w);
        return w;
    }
    template<class F>
    Button& button(string id, string title, F fn) {
        auto& b = field<Button>(std::move(id), std::move(title));
        b.keep(b.clicked.connect(std::move(fn)));
        return b;
    }
    gfx::SizeF measure(float w, float) override { return {w, layout(w, false)}; }
    void arrange(RectF box) override { setBounds(box); layout(box.width, true); }
};

class Chip final : public Button {
public:
    Color color;
    std::function<void()> clear;
    using Button::Button;
    void paint(Painter& p, UiContext& c) override {
        const auto ink = paintBackground(p, c).text;
        c.surface(p, {bounds.x + 9, bounds.y + 8, 20, 20}, color, c.itemRadius(5), ink, 1);
        c.text(p, {bounds.x + 36, bounds.y, bounds.width - 52, bounds.height}, accessibleName, ink, 13);
        if (states.selected) c.fill(p, {bounds.right() - 12, bounds.y + 15, 6, 6}, ink, 3);
    }
    bool onPointer(const PointerButtonEvent& e, UiContext& c) override {
        if (e.button != window::MouseButton::Right) return Button::onPointer(e, c);
        if (e.pressed) clear();
        return true;
    }
};

class Editor final : public Widget {
    GalleryOptions config;
    AppearancePreview preview;
    std::vector<Button*> tabs;
    std::vector<Widget*> pages;
    std::vector<std::function<void()>> refresh;
    std::vector<Chip*> chips;
    size_t active = 0;
    LineEdit* preset{};
    Page *content{}, *presets{};
    Look& look() { return draft.current; }

    void tab(string title, Widget& page) {
        auto& b = action(*this, "appearance/" + slug(title), title, [this, i = pages.size()] { select(i); });
        tabs.push_back(&b);
        pages.push_back(&page);
    }
    Page& addPage(const string& title) {
        auto& pane = emplace<ScrollArea>();
        pane.semanticId = "appearance/scroll-" + slug(title);
        pane.horizontalPolicy = ScrollArea::ScrollPolicy::Never;
        tab(title, pane);
        auto& page = pane.emplace<Page>();
        page.accessibleName = title;
        return page;
    }
    void select(size_t i) {
        active = i;
        for (size_t j = 0; j < tabs.size(); ++j) {
            pages[j]->visible = tabs[j]->states.selected = i == j;
            tabs[j]->variant = i == j ? Variant::Primary : Variant::Ghost;
        }
        if (auto* ctx = contextPtr()) {
            arrange(bounds);
            if (!active) ctx->focus(palettes);
        }
        requestFrame();
    }
    void sync(bool clearFilter = false) {
        look().zoom = std::clamp(look().zoom, config.minZoom, config.maxZoom);
        const auto& s = palettes->display(look(), clearFilter);
        for (size_t i = 0; i < roles.size(); ++i) {
            auto& chip = *chips[i];
            const Role& r = roles[i];
            auto overrideColor = look().colors.find(r.id);
            chip.states.selected = overrideColor != look().colors.end();
            chip.color = chip.states.selected ? overrideColor->second : r.sample(s);
            chip.tooltip = chip.accessibleName + "  " + hex(chip.color);
            if (chip.states.selected) chip.tooltip += " · Right-click to reset";
        }
        for (auto& update : refresh) update();
        requestFrame();
    }
    void changed(bool clearFilter = false) {
        sync(clearFilter);
        preview(draft, false);
    }

    template<class Enum, class Names>
    void choices(Page& page, string id, const Names& names, Enum& slot) {
        for (size_t i = 0; i < names.size(); ++i) {
            auto& b = page.button(id + "/" + slug(names[i]), names[i], [this, &slot, i] {
                slot = static_cast<Enum>(i);
                changed();
            });
            if (id == "button") b.buttonStyleOverride = ButtonStylePreset(i);
            refresh.emplace_back([i, &slot, &b] {
                b.states.selected = i == size_t(slot);
                b.variant = b.states.selected ? Variant::Primary : Variant::Tonal;
            });
        }
    }
    void styles(Page& p) {
        p.section("Button style", 4);
        choices(p, "button", buttons, look().controls.buttonStyle);
        p.section("Interface style", 3);
        choices(p, "interface", surfaces, look().controls.interfaceStyle);
        p.section("Spacing", 3);
        choices(p, "density", densities, look().controls.density);
    }
    string name(const Role& r) const {
        auto it = config.colorLabels.find(r.id);
        return it == config.colorLabels.end() ? r.name : it->second;
    }
    void chooseColor(const string& id, Chip& chip) {
        auto d = std::make_unique<dialogs::ColorPickerDialog>(chip.color);
        d->semanticId = "appearance/color-picker";
        d->heading.accessibleName = chip.accessibleName;
        d->setAlphaEnabled(supportsAlpha(id));
        d->setContrastTarget(resolve(look()).paper);
        d->keep(d->colorAccepted.connect([this, id](Color color) {
            if (!supportsAlpha(id)) color.a = 255;
            look().colors[id] = color;
            changed();
        }));
        push(std::move(d));
    }
    void clearColor(const string& id) {
        look().colors.erase(id);
        changed();
    }
    void resetMenu() {
        auto menu = std::make_unique<PopupMenu>();
        for (const auto& r : roles)
            if (look().colors.contains(r.id)) menu->addItem(r.id, name(r));
        menu->keep(menu->triggered.connect([this](string id) { clearColor(id); }));
        push(std::move(menu), find("appearance/reset-color")->bounds);
    }
    void colors(Page& p) {
        p.section("Custom colors", 2);
        auto& clear = p.button("clear-colors", "Reset all colors", [this] { look().colors.clear(); changed(); });
        auto& reset = p.button("reset-color", "Reset one color…", [this] { resetMenu(); });
        refresh.emplace_back([this, &clear, &reset] {
            reset.states.enabled = clear.states.enabled = !look().colors.empty();
        });
        const std::map<string, string> groups{{"accent", "Content and window"}, {"button", "Controls and surfaces"},
            {"link", "Links and messages"}, {"pressed", "Control states and message text"},
            {"scrim", "Overlays and opacity"}, {"purple", config.accentGroup}};
        for (const auto& r : roles) {
            const string id = r.id;
            if (auto group = groups.find(id); group != groups.end()) p.section(group->second, 3, 160);
            auto& chip = p.field<Chip>("color/" + id, name(r));
            chip.keep(chip.clicked.connect([this, &chip, id] { chooseColor(id, chip); }));
            chip.clear = [this, id] { clearColor(id); };
            chips.push_back(&chip);
        }
        p.note.accessibleName = "Right-click a custom color to reset it. Text contrast adjusts automatically.";
    }
    void push(std::unique_ptr<Widget> w, std::optional<RectF> anchor = {}) {
        OverlayStack::ancestor(*this)->push(std::move(w), *contextPtr(), anchor);
    }
    int scaled(double pixels) const {
        return std::clamp(int(std::lround(pixels * 100 / config.baseSize)), config.minZoom, config.maxZoom);
    }
    int pixels() const {
        return int(std::lround(std::clamp(draft.current.zoom, config.minZoom, config.maxZoom) *
                               .01 * config.baseSize));
    }
    void resizeBy(int offset) {
        if (config.zoomStep)
            look().zoom = std::clamp(look().zoom + config.zoomStep * offset, config.minZoom, config.maxZoom);
        else look().zoom = scaled(pixels() + offset);
        changed();
    }
    void chooseFont() {
        auto d = std::make_unique<dialogs::FontPickerDialog>();
        d->semanticId = "appearance/font-picker";
        dialogs::FontSelection selection;
        selection.path = look().font;
        selection.monospaceOnly = config.monospaceOnly;
        selection.sizePt = float(pixels()) * (72.f / 96.f);
        d->setSelection(selection);
        const auto initialSize = d->selectedFont().sizePt;
        d->keep(d->fontAccepted.connect([this, initialSize](dialogs::FontSelection font) {
            const auto file = detail::fontPath(font.path);
            if (font.faceIndex || !detail::validFontFile(file) || !gfx::FontFace::loadFile(file)) {
                content->note.accessibleName = "Choose a single-face TrueType font.";
                requestFrame();
                return;
            }
            content->note.accessibleName.clear();
            look().font = font.path;
            if (font.sizePt != initialSize) look().zoom = scaled(font.sizePt * (96. / 72.));
            changed();
        }));
        push(std::move(d));
    }

    void toggle(string id, string title, bool Look::*member) {
        auto& box = content->field<CheckBox>(std::move(id), std::move(title), look().*member);
        box.keep(box.toggled.connect([this, member](bool enabled) {
            look().*member = enabled;
            changed();
        }));
        refresh.emplace_back([this, member, &box] { box.states.checked = look().*member; });
    }
    void textControls() {
        auto& p = *content;
        p.section(config.monospaceOnly ? "Monospace font" : "Font", 2);
        auto& font = p.button("font", "Choose font…", [this] { chooseFont(); });
        p.button("font-default", "Use default font", [this] { look().font.clear(); changed(); });
        p.section(config.zoomStep ? "Document zoom" : "Text size", 3, 90);
        auto& down = p.button("smaller", "Smaller", [this] { resizeBy(-1); });
        auto& size = p.button("size", "Reset", [this] { look().zoom = config.defaults.zoom; changed(); });
        auto& up = p.button("larger", "Larger", [this] { resizeBy(1); });
        size.tooltip = "Reset text size";
        refresh.emplace_back([this, &font, &size, &up, &down] {
            auto& path = look().font;
            font.accessibleName = (path.empty() ? config.fontLabel : detail::fontName(path)) + "…";
            font.tooltip = path.empty() ? "Choose font" : path;
            size.accessibleName = config.zoomStep ? to_string(look().zoom) + "%" : to_string(pixels()) + " px";
            down.states.enabled = look().zoom > config.minZoom;
            up.states.enabled = look().zoom < config.maxZoom;
        });
        p.section("Display and toolbar", 2, 180);
        toggle("framed", "Filled toolbar buttons", &Look::framed);
        toggle("tint", "Accent icons", &Look::tint);
        if (!config.highlightLabel.empty()) toggle("highlight", config.highlightLabel, &Look::highlight);
        toggle("reduced-motion", "Reduce motion", &Look::reducedMotion);
        toggle("desktop", "Compact desktop mode", &Look::desktop);
        p.note.accessibleName = "Compact desktop mode uses square corners and tight spacing.";
    }
    void status(string note) {
        presets->note.accessibleName = std::move(note);
        requestFrame();
    }
    void save() {
        string name = preset->text();
        auto start = name.find_first_not_of(" \n\r\t");
        if (start == string::npos) return status("Enter a preset name.");
        name = name.substr(start, name.find_last_not_of(" \n\r\t") - start + 1);
        if (name.size() > 96 || name.find_first_of("\n\r") != string::npos)
            return status("Use a single line of up to 96 bytes.");
        if (draft.saved.size() == 64 && !draft.saved.contains(name))
            return status("Delete a preset to make room for another.");
        draft.saved[name] = look();
        status("Choose Apply to keep “" + name + "”.");
        sync();
    }
    void browsePresets(bool remove) {
        auto menu = std::make_unique<PopupMenu>();
        menu->semanticId = "appearance/preset-list";
        for (const auto& item : draft.saved)
            menu->addItem(item.first, item.first).semanticId = "preset/" + item.first;
        menu->keep(menu->triggered.connect([this, remove](string id) {
            auto found = draft.saved.find(id);
            if (found == draft.saved.end()) return;
            preset->setText(id);
            if (remove) draft.saved.erase(found);
            else look() = found->second;
            status((remove ? "Removed “" : "Previewing “") + id + "”.");
            changed(true);
        }));
        push(std::move(menu), find(remove ? "appearance/delete" : "appearance/load")->bounds);
    }
    void clipboard(bool copy) {
        auto* w = contextPtr()->window;
        if (!w) return status("The clipboard is unavailable.");
        if (copy) {
            w->setClipboardText(encode(look()));
            return status("Copied the current appearance.");
        }
        auto pasted = decode(w->clipboardText());
        if (!pasted) return status("The clipboard does not contain a valid appearance.");
        look() = *pasted;
        status("Previewing the pasted appearance.");
        changed(true);
    }
    void savedControls() {
        auto& p = *presets;
        p.section("Preset name", 1);
        preset = &p.field<LineEdit>("preset-name");
        preset->accessibleName = "Preset name";
        preset->placeholder = "Name this look";
        preset->keep(preset->enterPressed.connect([this] { save(); }));
        p.section("My presets", 3, 104);
        p.button("save", "Save preset", [this] { save(); }).variant = Variant::Primary;
        auto& load = p.button("load", "Load…", [this] { browsePresets(false); });
        auto& erase = p.button("delete", "Delete…", [this] { browsePresets(true); });
        refresh.emplace_back([this, &load, &erase] {
            load.states.enabled = erase.states.enabled = !draft.saved.empty();
        });
        p.section("Share with another Nuski app", 2);
        p.button("copy", "Copy appearance", [this] { clipboard(true); }).tooltip =
            "Copies colors, control styles, the font path and zoom";
        p.button("paste", "Paste appearance", [this] { clipboard(false); });
    }
public:
    Library draft;
    Palettes* palettes;
    Editor(Library initial, GalleryOptions opts, AppearancePreview fn)
        : Widget(SemanticRole::Panel, "Appearance"), config(std::move(opts)),
          preview(std::move(fn)), draft(std::move(initial)) {
        semanticId = "appearance";
        preferred = {756, 442};
        flexGrow = flexShrink = 1;
        config.baseSize = std::clamp(config.baseSize, 1, 512);
        config.minZoom = std::clamp(config.minZoom, 20, 300);
        config.maxZoom = std::clamp(config.maxZoom, config.minZoom, 300);
        config.zoomStep = std::clamp(config.zoomStep, 0, 280);
        if (draft.current.theme.empty()) draft.current.theme = config.defaults.theme;
        palettes = &emplace<Palettes>(config, [this](string id) {
            look().theme = std::move(id);
            changed();
        });
        tab("Themes", *palettes);
        styles(addPage("Controls"));
        colors(addPage("Colors"));
        content = &addPage(config.contentTitle);
        textControls();
        presets = &addPage("Presets");
        savedControls();
        select(0);
        sync();
    }
    void defaults() {
        look() = config.defaults;
        status("Defaults restored. Your saved presets are unchanged.");
        changed(true);
    }
    void arrange(RectF box) override {
        setBounds(box);
        const float dx = (box.width + 4) / tabs.size();
        for (size_t i = 0; i < tabs.size(); ++i)
            tabs[i]->arrange({box.x + dx * i, box.y, dx - 4, 34});
        pages[active]->arrange({box.x, box.y + 48, box.width, std::max(1.f, box.height - 48)});
    }
    void paint(Painter& p, UiContext& c) override {
        c.fill(p, {bounds.x, bounds.y + 40, bounds.width, 1}, c.theme.divider);
    }
    bool onKey(const KeyEvent& e, UiContext& ctx) override {
        if (!e.pressed || e.key != window::Key::Tab || !(e.mods & window::ModCtrl)) return false;
        const auto n = tabs.size();
        select((active + ((e.mods & window::ModShift) ? n - 1 : 1)) % n);
        if (active) ctx.focus(tabs[active]);
        return true;
    }
};
} // namespace

void gallery(ui::OverlayStack& stack, ui::UiContext& context, Library initial,
             AppearancePreview preview, GalleryOptions options) {
    auto dialog = std::make_unique<ui::ModalDialog>("Appearance");
    auto* modal = dialog.get();
    modal->preferred.width = 800;
    modal->semanticId = "themes";
    auto& view = modal->body.emplace<Editor>(initial, std::move(options), preview);
    modal->initialFocus = WeakRef<ui::Widget>(*view.palettes);
    auto& footer = modal->buttonBar;
    action(footer, "appearance/defaults", "Defaults", [&view] { view.defaults(); }, Variant::Ghost);
    footer.emplace<ui::Widget>().flexGrow = 1;
    action(footer, "themes/cancel", "Cancel", [modal] { modal->reject(); });
    action(footer, "themes/apply", "Apply", [modal] { modal->accept(); }, Variant::Primary);
    modal->keep(modal->finished.connect([&view, preview, initial = std::move(initial)](bool applied) {
        preview(applied ? view.draft : initial, applied);
    }));
    stack.push(std::move(dialog), context);
}
} // namespace nuski::appearance
