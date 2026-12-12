#include <nuski/agent/agent_bridge.h>
#include <nuski/core/cli.h>
#include <nuski/gpu/gpu_presenter.h>
#include <nuski/ui/kit.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <iostream>

namespace {
using namespace nuski;
using namespace nuski::ui;
using Json = core::JsonValue;
constexpr unsigned width = 1140, height = 700;

struct Gallery {
    OverlayStack root;
    Json::Array catalog;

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
        choices.preferred.height = 146;
        auto& column = choices.emplace<FlexBox>(Direction::Column, 6);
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
        list.preferred.height = 200;
        list.flexGrow = 1;
        mode.keep(mode.changed.connect([&list](size_t index) { list.setMode(VirtualList::Mode(index)); }));
    }

    Gallery() {
        root.semanticId = "gallery";
        root.role = SemanticRole::Window;
        auto& shell = root.emplace<FlexBox>();
        auto& nav = example(shell.emplace<NavRail>(), "NavRail", "theme");
        nav.flexShrink = 0;
        nav.emplace<Label>("Nuski", 22);
        nav.emplace<Label>("Color theme", 13, true);
        nav.addItem("light", "Daylight", "D");
        nav.addItem("dark", "Midnight", "M");
        nav.addItem("paper", "Paper", "P");
        nav.select("light");
        auto& page = shell.emplace<FlexBox>(Direction::Column, 18, 24);
        page.flexGrow = 1;
        auto& head = example(page.emplace<PageHeader>("Workspace", "Profile and notifications", false),
                             "PageHeader", "header");
        example(head.actions.emplace<ToolButton>("?", "About Nuski"), "ToolButton", "header/info");
        example(head.actions.emplace<Button>("Edit profile"), "Button", "header/edit");
        auto& cards = page.emplace<FlexBox>(Direction::Row, 16);
        cards.flexGrow = 1;
        auto& bar = example(page.emplace<SaveBar>("Profile changes"), "SaveBar", "changes");
        bar.setDirty(true);
        bar.children()[1]->semanticId = "changes/discard";
        bar.children()[2]->semanticId = "changes/save";
        profile(cards, bar);
        projects(cards);
    }

    void bind(UiContext& c) {
        auto& nav = static_cast<NavRail&>(*root.find("theme"));
        auto& info = static_cast<ToolButton&>(*root.find("header/info"));
        auto& edit = static_cast<Button&>(*root.find("header/edit"));
        auto weak = WeakRef<UiContext>(c);
        nav.keep(nav.selected.connect(weak, [](UiContext& c, std::string key) {
            auto theme = key == "dark" ? Theme::Midnight : key == "paper" ? Theme::Paper : Theme::Daylight;
            c.theme = themeTokens(theme);
        }));
        edit.keep(edit.clicked.connect(weak, [this](UiContext& c) { c.focus(root.find("profile/name")); }));
        info.keep(info.clicked.connect(weak, [this](UiContext& c) {
            root.push(std::make_unique<ConfirmDialog>("Nuski", "Desktop widget gallery", "Done"), c);
        }));
    }
};

std::optional<gfx::FontFace> loadFont(bool headless) {
    if (headless)
        if (auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT)) return font;
    if (auto font = gfx::defaultSystemFont())
        return gfx::FontFace::loadFile(font->path, font->face_index);
    return {};
}

void paint(Widget& root, UiContext& c) {
    auto& w = *c.window;
    if (!c.presenter->resize(w.physicalWidth(), w.physicalHeight(), w.scale())) return;
    gfx::DrawList frame;
    c.RenderFrame(root, frame, float(w.logicalWidth()), float(w.logicalHeight()), w.scale());
    c.presenter->present(frame, c.glyphs.atlas, c.sprites.atlas, c.rgba(c.theme.window));
}

int native(Gallery& gallery, gfx::FontFace face) {
    EventLoop loop;
    window::WindowConfig config;
    config.title = "Nuski Gallery";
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
    window->setEventCallback([&](const window::InputEvent& event) {
        if (std::holds_alternative<window::CloseEvent>(event)) loop.quit();
        else if (std::holds_alternative<window::PaintEvent>(event)) paint(gallery.root, c);
        else if (std::holds_alternative<window::ResizeEvent>(event)) window->requestFrame();
        else c.dispatch(gallery.root, event);
    });
    window->show();
    loop.run();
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

int run(const CliResult& args) {
    Gallery gallery;
    bool batch = args.has("headless-audit") || args.has("screenshot") ||
                 args.has("agent-socket") || args.has("agent-stdio");
    if (args.has("dump-catalog")) {
        std::cout << Json(gallery.catalog).serialize() << std::endl;
        if (!batch) return 0;
    }
    auto font = loadFont(batch);
    if (!font) {
        std::cerr << "No usable font found\n";
        return 1;
    }
    return batch ? headless(gallery, *font, args) : native(gallery, *font);
}
} // namespace

int main(int argc, char** argv) {
    nuski::CliParser parser;
    parser.addFlag("dump-catalog");
    parser.addFlag("headless-audit");
    parser.addFlag("agent-stdio");
    parser.addOption("screenshot");
    parser.addOption("agent-socket");
    auto args = parser.parse(argc, argv);
    if (!args || !args.positionals.empty() || args.helpRequested()) {
        std::cerr << "nuski_gallery [--dump-catalog] [--headless-audit] [--screenshot PATH] "
                     "[--agent-socket PATH | --agent-stdio]\n";
        return args.helpRequested() ? 0 : 2;
    }
    if (args.versionRequested()) {
        std::cout << "Nuski 0.1.0\n";
        return 0;
    }
    return run(args);
}
