// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/preferences_dialog.h>
#include <nuski/ui/scroll_area.h>
#include <nuski/ui/text_controls.h>

#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using namespace nuski;
using namespace nuski::dialogs;
using namespace nuski::ui;

void require(bool ok, std::source_location location = std::source_location::current()) {
    if (!ok) throw std::runtime_error("preferences assertion on line " + std::to_string(location.line()));
}

PreferenceField field(std::string key, std::string label, PreferenceValue value) {
    PreferenceField result;
    result.key = std::move(key);
    result.label = std::move(label);
    result.defaultValue = result.value = std::move(value);
    return result;
}

std::vector<PreferencePage> model() {
    auto password = field("account/password", "Passphrase", std::string("unindexed-fixture"));
    password.secret = true;
    auto notes = field("notes", "Notes", std::string{});
    notes.multiline = true;
    auto scale = field("scale", "Display scale", 0);
    scale.choices = {"Small", "Medium", "Large"};
    auto name = field("account/name", "Profile name", std::string("Original"));
    name.action = {"fill", "Fill", "Use a sample name", [](PreferencesDialog&, Widget& input, UiContext&) {
        dynamic_cast<LineEdit&>(input).setText("Sample");
    }};
    PreferenceGroup account;
    account.title = "Profile";
    account.fields = {name, password, notes, scale};

    PreferenceGroup table;
    table.title = "Flags";
    table.tabular = true;
    for (int i = 0; i < 24; ++i)
        table.fields.push_back(field("flag" + std::to_string(i), "Feature " + std::to_string(i), false));
    auto limit = field("limit", "Entry limit", 4);
    limit.minimum = 1;
    limit.maximum = 10;
    table.fields.push_back(limit);
    return {{"General", {account}, {}}, {"Expert", {table}, {}}};
}

struct Fixture {
    UiContext ctx{gfx::FontFace::loadFile(NUSKI_TEST_FONT).value()};
    OverlayStack root;
    gfx::DrawList draw;
    PreferencesDialog* dialog{};
    PreferenceChanges submitted;
    int calls{};
    bool closing{}, canceled{};

    Fixture() {
        auto form = std::make_unique<PreferencesDialog>(model());
        dialog = form.get();
        dialog->keep(dialog->submitted.connect([this](const PreferenceChanges& changes, bool close) {
            submitted = changes;
            closing = close;
            ++calls;
        }));
        dialog->keep(dialog->finished.connect([this](bool ok) { canceled = !ok; }));
        root.push(std::move(form), ctx);
        frame();
    }

    void frame() { ctx.RenderFrame(root, draw, 900, 580); }

    template<class T>
    T& get(const std::string& id) {
        auto* control = dynamic_cast<T*>(root.find("preferences/" + id));
        require(control != nullptr);
        return *control;
    }

    void click(const std::string& id) { get<Button>(id).activate(ctx); }

    void key(Key code, std::uint8_t mods = window::ModNone) {
        KeyEvent event;
        event.key = code;
        event.pressed = true;
        event.mods = mods;
        require(ctx.dispatch(root, event));
    }
};

void searchAndKeys() {
    Fixture f;
    auto& search = f.get<LineEdit>("find");
    const auto& secret = f.get<LineEdit>("account/password");
    require(secret.passwordMode && secret.sensitiveData);
    search.setText(secret.text());
    require(f.get<Label>("empty").visible);
    search.setText("EXPERT feature");
    require(!secret.interactive() && f.get<CheckBox>("flag0").interactive());
    f.key(Key::Return);
    require(f.ctx.focused() == &f.get<CheckBox>("flag0"));
    f.key(Key::F, window::ModCtrl);
    require(f.ctx.focused() == &search && search.selectedText() == "EXPERT feature");
    f.key(Key::Escape);
    require(search.text().empty() && secret.interactive());
    auto& notes = f.get<TextEdit>("notes");
    f.ctx.focus(&notes);
    f.key(Key::Return);
    require(notes.text() == "\n" && !f.calls);
    f.click("notes/reset");
    require(!f.dialog->dirty());
    f.ctx.focus(&f.get<Button>("page/General"));
    f.key(Key::Up);
    require(f.dialog->currentPage() == "Expert");
    f.key(Key::Down);
    require(f.dialog->currentPage() == "General");
}

void draftAndValidation() {
    Fixture f;
    auto& name = f.get<LineEdit>("account/name");
    auto& limit = f.get<LineEdit>("limit");
    f.click("account/name/fill");
    require(f.dialog->dirty() && name.text() == "Sample");
    limit.setText("88");
    f.click("apply");
    f.frame();
    require(!f.calls && f.dialog->currentPage() == "Expert");
    require(f.ctx.focused() == &limit && !limit.clippedBounds.empty());
    require(f.get<Label>("limit/error").interactive());
    auto& scroll = f.get<ScrollArea>("settings");
    require(scroll.offset() > 0);
    limit.setText("8");
    require(!f.get<Label>("limit/error").visible);
    f.click("page/General");
    f.frame();
    f.get<ComboBox>("scale").select(2);
    f.click("apply");
    require(f.calls == 1 && !f.closing);
    const PreferenceChanges expected{{"account/name", std::string("Sample")}, {"scale", 2}, {"limit", 8}};
    require(f.submitted == expected);
    // The first edit made while persistence was pending must survive its reply.
    name.setText("Newer");
    f.dialog->acknowledge(f.submitted);
    require(f.dialog->dirty() && name.text() == "Newer");
    f.click("page/Expert");
    f.frame();
    require(scroll.offset() > 0);
    require(f.dialog->showError("account/name", "Name in use"));
    require(f.ctx.focused() == &name);
    name.setText("Another");
    auto partial = f.dialog->stageChanges("account/");
    const PreferenceChanges account{{"account/name", std::string("Another")}};
    require(partial.has_value());
    require(*partial == account);
    require(f.dialog->dirty());
    f.click("cancel");
    require(f.canceled && !f.root.top());
}

void saveAndClose() {
    Fixture f;
    require(f.dialog->selectPage("Expert"));
    f.click("flag0");
    f.click("apply");
    const PreferenceChanges changes{{"flag0", true}};
    require(f.submitted == changes);
    f.dialog->acknowledge(f.submitted);
    require(!f.dialog->dirty() && f.root.top());
    f.click("save");
    require(f.closing && f.submitted.empty() && f.root.top());
    f.dialog->accept();
    require(!f.canceled && !f.root.top());
}
} // namespace

int main() {
    searchAndKeys();
    draftAndValidation();
    saveAndClose();
}
