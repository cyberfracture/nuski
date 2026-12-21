// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/agent_bridge.h>
#include <nuski/core/cli.h>
#include <nuski/core/reactive.h>
#include <nuski/gpu/gpu_presenter.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/icons.h>
#include <nuski/ui/kit.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>
#include "buttons.h"

#include <iostream>
#include <optional>

namespace {
using namespace nuski;
using namespace nuski::ui;
using Json = core::JsonValue;
constexpr unsigned width = 1140, height = 700;

gfx::Image makePreviewBadge() {
    constexpr unsigned w = 128, h = 64;
    gfx::Image image{w, h, std::vector<std::uint8_t>(size_t(w) * h * 4, 255)};
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            const size_t idx = (size_t(y) * w + x) * 4;
            const bool band = ((x + y) / 16) % 2 == 0;
            image.pixels[idx + 0] = static_cast<std::uint8_t>(band ? 34 + x : 24 + x / 2);
            image.pixels[idx + 1] = static_cast<std::uint8_t>(band ? 108 + y : 76 + y);
            image.pixels[idx + 2] = static_cast<std::uint8_t>(band ? 196 : 164);
        }
    }
    return image;
}

std::string showcaseCell(std::size_t row, std::size_t col) {
    static constexpr const char* names[]{"Aurora", "Beacon", "Cascade", "Drift", "Ember", "Flux"};
    static constexpr const char* states[]{"Healthy", "Active", "Queued", "Synced"};
    static constexpr const char* owners[]{"Desktop", "Platform", "Design", "Runtime"};
    if (col == 0) return "N-" + std::to_string(row + 1);
    if (col == 1) return std::string(names[row % 6]) + " service";
    if (col == 2) return owners[row % 4];
    if (col == 3) return states[row % 4];
    return std::to_string(82 + int(row % 17)) + "%";
}

struct Gallery {
    ActionRegistry actions_;
    Observable<int> dataRows_{42};
    std::optional<Computed<std::string>> dataSummary_;
    OverlayStack root;
    Json::Array catalog;
    TabBar* tabs_{};
    StackBox* pages_{};
    PageHeader* workspaceHeader_{};
    PageHeader* buttonsHeader_{};
    ToastHost* toasts_{};
    UiContext* context_{};
    bool paletteRegistered_{};

    template<class T>
    T& example(T& widget, std::string type, std::string id) {
        widget.semanticId = id;
        catalog.emplace_back(Json::Object{{"type", std::move(type)}, {"semanticId", std::move(id)}});
        return widget;
    }

    SectionCard& card(Widget& parent, std::string title, std::string id) {
        auto& section = example(parent.emplace<SectionCard>(title), "SectionCard", id);
        section.preferred.width = 1;
        section.flexGrow = section.body.flexGrow = 1;
        return section;
    }

    void profile(Widget& parent, SaveBar& bar) {
        auto& body = card(parent, "Public profile", "profile").body;
        example(body.emplace<Label>("Display name"), "Label", "profile/title");
        auto& name = example(body.emplace<LineEdit>("Taylor"), "LineEdit", "profile/name");
        name.accessibleName = "Display name";
        body.emplace<Label>("About");
        auto& bio = example(body.emplace<TextEdit>("Building a desktop workspace.\nBased in Portland."),
                            "TextEdit", "profile/bio");
        bio.accessibleName = "About";
        bio.flexGrow = 1;
        auto& row = example(body.emplace<SettingRow>("Show profile", "Visible to your team",
                                                    std::make_unique<ToggleSwitch>("Public", true)),
                            "SettingRow", "profile/sharing");
        auto& sharing = example(static_cast<ToggleSwitch&>(row.trailing), "ToggleSwitch", "profile/public");
        auto& language = example(body.emplace<ComboBox>(std::vector<std::string>{"English", "French", "Spanish"}),
                                 "ComboBox", "profile/language");
        language.accessibleName = "Language";
        auto dirty = [&bar](auto) { bar.setDirty(true); };
        name.keep(name.changed.connect(dirty));
        bio.keep(bio.changed.connect(dirty));
        sharing.keep(sharing.toggled.connect(dirty));
        language.keep(language.changed.connect(dirty));

        struct Profile {
            std::string name, bio;
            bool sharing;
            size_t language;
        };
        auto read = [&] { return Profile{name.text(), bio.text(), sharing.states.checked, language.currentIndex()}; };
        auto saved = std::make_shared<Profile>(read());
        bar.keep(bar.saveRequested.connect([saved, read, &bar] {
            *saved = read();
            bar.setDirty(false);
        }));
        bar.keep(bar.discardRequested.connect([&, saved] {
            name.setText(saved->name);
            bio.setText(saved->bio);
            sharing.setChecked(saved->sharing);
            language.select(saved->language);
            bar.setDirty(false);
        }));
    }

    void projects(Widget& parent) {
        auto& body = card(parent, "Project updates", "projects").body;
        auto& choices = example(body.emplace<ScrollArea>(), "ScrollArea", "updates");
        choices.preferred.height = 128;
        auto& column = choices.emplace<FlexBox>(Direction::Column, 6.f);
        example(column.emplace<CheckBox>("Email summary", true), "CheckBox", "updates/email");
        example(column.emplace<RadioButton>("Every morning", "rate", true), "RadioButton", "updates/daily");
        column.emplace<RadioButton>("Every Monday", "rate").semanticId = "updates/weekly";
        for (auto label : {"Mentions", "New files", "Milestones", "Comments"})
            column.emplace<CheckBox>(label).semanticId = std::string("updates/") + label;
        body.emplace<Divider>();
        auto& mode = example(body.emplace<SegmentedControl>(std::vector<std::string>{"List", "Compact", "Cards"}),
                             "SegmentedControl", "projects/view");
        mode.accessibleName = "Project layout";
        std::vector<VirtualList::Item> items;
        for (auto title : {"Field notes", "Design review", "Accessibility", "New workspace",
                           "Release notes", "Research", "Style guide", "Archive"})
            items.push_back({std::to_string(items.size()), title, "Shared with team"});
        auto& list = example(body.emplace<VirtualList>(items), "VirtualList", "projects/list");
        list.accessibleName = "Recent projects";
        list.preferred.height = 140;
        list.flexGrow = 1;
        mode.keep(mode.changed.connect([&list](size_t index) { list.setMode(VirtualList::Mode(index)); }));
    }

    void workspacePage(Widget& parent) {
        auto& box = parent.emplace<FlexBox>(Direction::Column, 14.f);
        auto& split = example(box.emplace<Splitter>(Direction::Row, 0.5f), "Splitter", "workspace/split");
        split.accessibleName = "Workspace panes";
        split.minPaneSize = 240.f;
        split.flexGrow = 1;
        auto& bar = example(box.emplace<SaveBar>("Profile changes"), "SaveBar", "changes");
        bar.setDirty(true);
        bar.discardButton().semanticId = "changes/discard";
        bar.saveButton().semanticId = "changes/save";
        profile(split, bar);
        projects(split);
    }

    void controlsPage(Widget& parent) {
        auto& box = parent.emplace<FlexBox>(Direction::Column, 14.f);
        auto& row = box.emplace<FlexBox>(Direction::Row, 16.f);
        row.preferred.height = 280;
        row.flexShrink = 0;

        auto& renderBody = card(row, "Render controls", "controls/render").body;
        renderBody.emplace<Label>("Quality target");
        auto& slider = example(renderBody.emplace<Slider>(0.f, 100.f, 65.f, 5.f), "Slider", "controls/slider");
        slider.accessibleName = "Quality target";
        renderBody.emplace<Label>("Build progress");
        auto& progress = example(renderBody.emplace<ProgressBar>(0.65f), "ProgressBar", "controls/progress");
        progress.accessibleName = "Build progress";
        auto& toastBtn = example(renderBody.emplace<Button>("Show notification", ButtonVariant::Primary),
                                 "Button", "controls/toast");
        toastBtn.flexShrink = 0;
        slider.keep(slider.valueChanged.connect([&progress](float v) { progress.setProgress(v / 100.f); }));

        auto& mediaBody = card(row, "Media and typography", "controls/media").body;
        auto& preview = example(mediaBody.emplace<ImageView>("Preview badge"), "ImageView", "controls/preview");
        preview.setImage("gallery/preview", makePreviewBadge());
        preview.scaleMode = ScaleMode::Contain;
        preview.cornerRadius = 8.f;
        preview.preferred = {180.f, 96.f};
        preview.flexShrink = 0;
        auto& summary = example(
            mediaBody.emplace<Label>(
                "Desktop controls scale across display densities while wrapping multi-line copy cleanly.",
                14.f, true),
            "Label", "controls/summary");
        summary.wordWrap = true;
        summary.flexGrow = 1;
    }


    void dataChrome(Widget& parent) {
        auto& body = card(parent, "Application chrome", "data/chrome").body;
        auto& menus = example(body.emplace<MenuBar>(&actions_), "MenuBar", "data/menubar");
        menus.flexShrink = 0;
        menus.addMenu("file", "File", {"data.add", "data.search"});
        menus.addMenu("view", "View", {"data.command", "data.settings"});

        auto& tools = example(body.emplace<ToolBar>(&actions_), "ToolBar", "data/toolbar");
        tools.flexShrink = 0;
        tools.addAction("data.search");
        tools.addAction("data.add");
        tools.addSeparator();
        tools.addAction("data.command");
        tools.addAction("data.settings");

        auto& status = example(body.emplace<StatusBar>(), "StatusBar", "data/statusbar");
        status.flexShrink = 0;
        status.setSegment("ready", "Ready", false);
        status.setSegment("cursor", "Ln 42, Col 7", true);
        dataSummary_ = makeComputed(
            [this] { return std::to_string(dataRows_.get()) + " rows synchronized"; }, dataRows_);
        status.keep(bindObservable(*dataSummary_, WeakRef<StatusBar>(status),
                                   [](StatusBar& bar, const std::string& text) {
                                       bar.setSegment("rows", text, true);
                                   }));
    }

    void dataReactive(Widget& parent) {
        auto& body = card(parent, "Reactive controls", "data/reactive").body;
        auto& row = example(body.emplace<FlexBox>(Direction::Row, 8.f), "FlexBox", "data/reactive/row");
        row.align = Align::Center;
        row.wrap = true;
        row.flexShrink = 0;
        auto& spin = example(row.emplace<SpinBox>(1.0, 99.0, double(dataRows_.get()), 1.0, 0),
                             "SpinBox", "data/spinbox");
        spin.accessibleName = "Synchronized row count";
        spin.flexShrink = 0;
        spin.keep(spin.valueChanged.connect([this](double value) {
            dataRows_.set(static_cast<int>(value));
        }));
        example(row.emplace<Badge>("Accent", BadgeTone::Accent), "Badge", "data/badge/accent");
        example(row.emplace<Badge>("Success", BadgeTone::Success), "Badge", "data/badge/success");
        auto& note = example(row.emplace<Label>("SpinBox updates Observable<int>, a computed string, and the StatusBar.",
                                                13.f, true),
                             "Label", "data/reactive/note");
        note.wordWrap = true;
        note.preferred.width = 300.f;
    }

    void dataTables(Widget& parent) {
        auto& body = card(parent, "Virtual data views", "data/views").body;
        auto& crumbs = example(body.emplace<Breadcrumb>(), "Breadcrumb", "data/breadcrumb");
        crumbs.flexShrink = 0;
        crumbs.setItems({"Workspace", "Data", "Virtual rows"});

        auto& table = example(body.emplace<TableView>(), "TableView", "data/table");
        table.flexShrink = 0;
        table.preferred.height = 204.f;
        table.accessibleName = "Service metrics";
        table.setColumns({{"id", "ID", 72.f, 56.f, true, true},
                          {"name", "Service", 170.f, 90.f, true, true},
                          {"owner", "Owner", 126.f, 80.f, true, true},
                          {"state", "State", 112.f, 76.f, true, true},
                          {"load", "Load", 96.f, 64.f, true, true}});
        table.setVirtualModel(256, [](std::size_t row, std::size_t col) { return showcaseCell(row, col); });
        table.setSort(1, SortOrder::Ascending);
        table.selectRow(2);

        auto& tree = example(body.emplace<TreeView>(), "TreeView", "data/tree");
        tree.flexShrink = 0;
        tree.preferred.height = 176.f;
        tree.accessibleName = "Workspace files";
        tree.setRoots({{"workspace", "Workspace", "4 areas",
                        {{"src", "src", "18 files",
                          {{"ui", "ui", "widgets", {}, false},
                           {"gfx", "gfx", "renderer", {}, false}},
                          true},
                         {"tests", "tests", "42 files", {}, false}},
                        true},
                       {"archive", "Archive", "compressed", {}, false}});
        tree.selectId("ui");
    }

    void dataRich(Widget& parent) {
        auto& body = card(parent, "Rich content", "data/rich").body;
        auto& rich = example(body.emplace<RichText>(std::vector<TextSpan>{
                                 {"Data views stay ", false, false, false, false, std::nullopt, {}},
                                 {"fully virtualized", true, false, false, false, std::nullopt, {}},
                                 {" while ", false, false, false, false, std::nullopt, {}},
                                 {"render(row, column)", false, false, false, true, std::nullopt, {}},
                                 {" supplies only visible cells. ", false, false, false, false, std::nullopt, {}},
                                 {"Open documentation", false, false, true, false, std::nullopt,
                                  [this] {
                                      toasts_->show("Documentation", "RichText link activated", 2500,
                                                    ToastSeverity::Info);
                                  }},
                             }),
                             "RichText", "data/richtext");
        rich.flexShrink = 0;
        rich.accessibleName = "Virtualization overview";

        auto& accordion = example(body.emplace<Accordion>(), "Accordion", "data/accordion");
        accordion.flexShrink = 0;
        auto overview = std::make_unique<Label>("Columns remain sortable and resizable at every density.", 13.f, true);
        overview->semanticId = "data/accordion/overview_body";
        overview->wordWrap = true;
        accordion.addSection("Performance notes", std::move(overview), true);
        auto details = std::make_unique<Label>("Collapsed details stay out of the accessibility tree until expanded.",
                                               13.f, true);
        details->semanticId = "data/accordion/details_body";
        details->wordWrap = true;
        accordion.addSection("Implementation details", std::move(details), false);
    }

    void dataPage(Widget& parent) {
        auto& scroll = example(parent.emplace<ScrollArea>(), "ScrollArea", "data/scroll");
        scroll.accessibleName = "Data and chrome showcase";
        auto& box = scroll.emplace<FlexBox>(Direction::Column, 12.f);
        dataChrome(box);
        dataReactive(box);
        dataTables(box);
        dataRich(box);
    }

    void openCommandPalette() {
        if (!context_ || root.top()) return;
        auto palette = std::make_unique<CommandPalette>(actions_);
        if (!paletteRegistered_) {
            example(*palette, "CommandPalette", palette->semanticId);
            paletteRegistered_ = true;
        }
        CommandPalette::open(std::move(palette), root, *context_);
    }

    void registerDataActions() {
        catalog.emplace_back(Json::Object{{"type", "ActionRegistry"}, {"semanticId", "data/actions"}});
        actions_.registerAction({"data.search", "Search data", "Ctrl+F", std::string(icons::search),
                                 Key::F, window::ModCtrl, true, false, false,
                                 [this] { openCommandPalette(); }});
        actions_.registerAction({"data.add", "Add row", {}, std::string(icons::plus),
                                 Key::Unknown, window::ModNone, true, false, false,
                                 [this] {
                                     toasts_->show("Row added", "The virtual model remains lightweight", 2500,
                                                   ToastSeverity::Success);
                                 }});
        actions_.registerAction({"data.command", "Command Palette", "Ctrl+K", std::string(icons::command),
                                 Key::K, window::ModCtrl, true, false, false,
                                 [this] { openCommandPalette(); }});
        actions_.registerAction({"data.settings", "Data settings", {}, std::string(icons::settings),
                                 Key::Unknown, window::ModNone, true, true, false,
                                 [this] { showView("data"); }});
    }

    void showView(std::string_view key) {
        tabs_->selectKey(key);
    }

    void syncView() {
        pages_->active = tabs_->currentIndex();
        const bool buttons = tabs_->currentKey() == "buttons";
        workspaceHeader_->visible = !buttons;
        buttonsHeader_->visible = buttons;
    }

    Gallery() {
        registerDataActions();
        root.semanticId = "gallery";
        root.role = SemanticRole::Window;
        auto& shell = root.emplace<FlexBox>();
        auto& nav = example(shell.emplace<NavRail>(), "NavRail", "theme");
        nav.flexShrink = 0;
        nav.emplace<Label>("Nuski", 22.f);
        nav.emplace<Label>("Color theme", 13.f, true);
        nav.addItem("light", "Daylight", "D");
        nav.addItem("dark", "Midnight", "M");
        nav.addItem("paper", "Paper", "P");
        nav.select("light");
        auto& page = shell.emplace<FlexBox>(Direction::Column, 14.f, 20.f);
        page.flexGrow = 1;
        auto& head = example(page.emplace<PageHeader>("Workspace", "Profile and notifications", false),
                             "PageHeader", "header");
        example(head.actions.emplace<ToolButton>("?", "About Nuski"), "ToolButton", "header/info");
        example(head.actions.emplace<Button>("Edit profile"), "Button", "header/edit");
        workspaceHeader_ = &head;
        buttonsHeader_ = &example(page.emplace<PageHeader>("Buttons",
            "Use Tab to move between actions and Space to try them.", false), "PageHeader", "buttons/header");
        tabs_ = &example(page.emplace<TabBar>(), "TabBar", "view/tabs");
        tabs_->accessibleName = "Gallery views";
        tabs_->addTab("workspace", "Workspace");
        tabs_->addTab("controls", "Controls");
        tabs_->addTab("data", "Data & Chrome");
        tabs_->addTab("buttons", "Buttons");
        pages_ = &page.emplace<StackBox>();
        pages_->flexGrow = 1;
        workspacePage(*pages_);
        controlsPage(*pages_);
        dataPage(*pages_);
        gallery::addButtonPage(*pages_, *buttonsHeader_, catalog);
        tabs_->keep(tabs_->changed.connect([this](std::string) { syncView(); }));
        syncView();
        {
            auto palette = std::make_unique<CommandPalette>(actions_);
            example(*palette, "CommandPalette", palette->semanticId);
            paletteRegistered_ = true;
        }
        toasts_ = &example(root.emplace<ToastHost>(), "ToastHost", "notifications");
        toasts_->accessibleName = "Notifications";
    }

    void bind(UiContext& c) {
        context_ = &c;
        actions_.bindShortcuts(c);
        auto& nav = static_cast<NavRail&>(*root.find("theme"));
        auto& info = static_cast<ToolButton&>(*root.find("header/info"));
        auto& edit = static_cast<Button&>(*root.find("header/edit"));
        auto& toastBtn = static_cast<Button&>(*root.find("controls/toast"));
        auto weak = WeakRef<UiContext>(c);
        nav.keep(nav.selected.connect(weak, [](UiContext& ctx, std::string key) {
            auto theme = key == "dark" ? Theme::Midnight : key == "paper" ? Theme::Paper : Theme::Daylight;
            ctx.theme = themeTokens(theme);
        }));
        edit.keep(edit.clicked.connect(weak, [this](UiContext& ctx) {
            showView("workspace");
            ctx.focus(root.find("profile/name"));
        }));
        info.keep(info.clicked.connect(weak, [this](UiContext& ctx) {
            root.push(std::make_unique<ConfirmDialog>("Nuski", "Desktop widget gallery", "Done"), ctx);
        }));
        toastBtn.keep(toastBtn.clicked.connect([this] {
            toasts_->show("Settings synced", "All controls responded cleanly", 3500, ToastSeverity::Success);
        }));
    }
};

struct ThemeCase {
    Theme theme;
    const char* name;
};

struct ViewportCase {
    unsigned width;
    unsigned height;
};

struct MatrixStats {
    int total{};
    int passed{};
    int failed{};
    Json::Array failures;
};

void applyAuditState(Gallery& gallery, std::string_view view) {
    gallery.toasts_->clear();
    gallery.showView(view);
    if (view == "controls")
        gallery.toasts_->show("Settings synced", "All controls responded cleanly", 0, ToastSeverity::Success);
}

void runAuditCase(Gallery& gallery, UiContext& c, gfx::DrawList& frame, float scale, ViewportCase vp,
                  ThemeCase tc, std::string_view state, MatrixStats& stats) {
    c.theme = themeTokens(tc.theme);
    applyAuditState(gallery, state);
    const auto missingBefore = c.glyphs.missingGlyphs;
    c.RenderFrame(gallery.root, frame, float(vp.width), float(vp.height), scale);
    const auto missingAfter = c.glyphs.missingGlyphs;
    c.glyphs.missingGlyphs = missingAfter - missingBefore;
    auto report = agent::runAudits(gallery.root, c, frame);
    c.glyphs.missingGlyphs = missingAfter;
    ++stats.total;
    if (report.passed) {
        ++stats.passed;
        return;
    }
    ++stats.failed;
    auto reportJson = report.toJson();
    stats.failures.emplace_back(Json::Object{
        {"theme", tc.name},
        {"scale", double(scale)},
        {"width", std::int64_t(vp.width)},
        {"height", std::int64_t(vp.height)},
        {"state", std::string(state)},
        {"violations", reportJson.getIf<Json::Object>()->at("violations")},
    });
}

void runViewportSlice(Gallery& gallery, UiContext& c, gfx::DrawList& frame, float scale, ViewportCase vp,
                      MatrixStats& stats) {
    static constexpr ThemeCase themes[]{
        {Theme::System, "System"},
        {Theme::Midnight, "Midnight"},
        {Theme::Graphite, "Graphite"},
        {Theme::Nord, "Nord"},
        {Theme::SolarizedDark, "SolarizedDark"},
        {Theme::Daylight, "Daylight"},
        {Theme::Paper, "Paper"},
        {Theme::Sage, "Sage"},
        {Theme::Amber, "Amber"},
    };
    for (auto tc : themes) {
        for (auto state : {"workspace", "controls", "data", "buttons"})
            runAuditCase(gallery, c, frame, scale, vp, tc, state, stats);
    }
}

int auditMatrix(Gallery& gallery, gfx::FontFace face) {
    static constexpr float scales[]{1.0f, 1.25f, 1.5f, 2.0f};
    static constexpr ViewportCase viewports[]{{960, 640}, {1140, 700}, {1440, 900}};
    HeadlessEventLoop loop;
    UiContext c(std::move(face), themeTokens(), &loop);
    c.reducedMotion = true;
    gallery.bind(c);
    gfx::DrawList frame;
    MatrixStats stats;
    for (float scale : scales) {
        for (auto vp : viewports) runViewportSlice(gallery, c, frame, scale, vp, stats);
    }
    Json::Object summary{{"total", std::int64_t(stats.total)},
                         {"passed", std::int64_t(stats.passed)},
                         {"failed", std::int64_t(stats.failed)},
                         {"failures", std::move(stats.failures)}};
    std::cout << Json(std::move(summary)).serialize() << std::endl;
    return stats.failed == 0 ? 0 : 1;
}

std::optional<gfx::FontFace> loadFont(bool headless) {
    if (headless)
        if (auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT)) return font;
    if (auto font = gfx::defaultSystemFont())
        return gfx::FontFace::loadFile(font->path, font->face_index);
    return {};
}

void paint(Widget& root, UiContext& c, gfx::DrawList& frame) {
    auto& w = *c.window;
    if (!c.presenter->resize(w.physicalWidth(), w.physicalHeight(), w.scale())) return;
    c.RenderFrame(root, frame, float(w.logicalWidth()), float(w.logicalHeight()), w.scale());
    c.presenter->present(frame, c.glyphs.atlas, c.sprites.atlas, c.rgba(c.theme.window));
}

int native(Gallery& gallery, gfx::FontFace face) {
    EventLoop loop;
    window::WindowConfig config;
    config.title = "Nuski Gallery";
    config.appId = "nuski_gallery";
    config.width = width;
    config.height = height;
    config.minWidth = 940;
    config.minHeight = 620;
    config.renderer = window::RendererPolicy::GpuFirst;
    auto window = window::Window::createNative(config, loop);
    if (!window) return 1;
    auto presenter = gpu::createPresenter(window->surfaceHandle(), config.renderer, window.get());
    UiContext c(std::move(face), themeTokens(), &loop);
    c.window = window.get();
    c.presenter = presenter.get();
    gallery.bind(c);
    gfx::DrawList frame;
    window->setEventCallback([&](const window::InputEvent& event) {
        if (std::holds_alternative<window::CloseEvent>(event)) loop.quit();
        else if (std::holds_alternative<window::PaintEvent>(event)) paint(gallery.root, c, frame);
        else if (std::holds_alternative<window::ResizeEvent>(event)) window->requestFrame();
        else c.dispatch(gallery.root, event);
    });
    window->setPlatformEventCallback([&](const window::PlatformEvent& e) { c.dispatch(gallery.root, e); });
    window->show();
    loop.run();
    window->setPlatformEventCallback({});
    window->setEventCallback({});
    return 0;
}

int serve(agent::AgentBridge& bridge, const CliResult& args) {
    if (auto path = args.value("agent-socket")) {
        std::string error;
        if (!bridge.startSocket(*path, &error)) {
            std::cerr << error << '\n';
            return 1;
        }
        while (bridge.serveConnection()) {}
        return 1;
    }
    if (args.has("agent-stdio")) bridge.serveStdio(std::cin, std::cout);
    return 0;
}

int headless(Gallery& gallery, gfx::FontFace face, const CliResult& args) {
    HeadlessEventLoop loop;
    UiContext c(std::move(face), themeTokens(), &loop);
    gallery.bind(c);
    agent::AgentBridge bridge(gallery.root, c, width, height);
    if (!bridge.settle()) return 1;
    if (auto path = args.value("screenshot"))
        if (!bridge.screenshot(*path)) return 1;
    if (args.has("headless-audit")) {
        auto report = bridge.audit();
        std::cout << report.toJson().serialize() << std::endl;
        if (!report.passed) return 1;
    }
    return serve(bridge, args);
}

bool isBatchMode(const CliResult& args) {
    return args.has("headless-audit") || args.has("audit-matrix") || args.has("screenshot") ||
           args.has("agent-socket") || args.has("agent-stdio");
}

int run(const CliResult& args) {
    Gallery gallery;
    const bool batch = isBatchMode(args);
    if (args.has("dump-catalog")) {
        std::cout << Json(gallery.catalog).serialize() << std::endl;
        if (!batch) return 0;
    }
    auto font = loadFont(batch);
    if (!font) {
        std::cerr << "No usable font found\n";
        return 1;
    }
    if (args.has("audit-matrix")) return auditMatrix(gallery, *font);
    return batch ? headless(gallery, *font, args) : native(gallery, *font);
}
} // namespace

int main(int argc, char** argv) {
    nuski::CliParser parser;
    parser.addFlag("dump-catalog");
    parser.addFlag("headless-audit");
    parser.addFlag("audit-matrix");
    parser.addFlag("agent-stdio");
    parser.addOption("screenshot");
    parser.addOption("agent-socket");
    auto args = parser.parse(argc, argv);
    if (!args || !args.positionals.empty() || args.helpRequested()) {
        std::cerr << "nuski_gallery [--dump-catalog] [--headless-audit] [--audit-matrix] "
                     "[--screenshot PATH] [--agent-socket PATH | --agent-stdio]\n";
        return args.helpRequested() ? 0 : 2;
    }
    if (args.versionRequested()) {
        std::cout << "Nuski " NUSKI_VERSION_STRING "\n";
        return 0;
    }
    return run(args);
}
