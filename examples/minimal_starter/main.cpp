// SPDX-License-Identifier: MIT-0
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/audits.h>
#include <nuski/core/cli.h>
#include <nuski/core/reactive.h>
#include <nuski/gfx/font.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/dsl.h>
#include <nuski/window/presenter.h>
#include <nuski/window/window.h>

#include <iostream>
#include <memory>
#include <optional>
#include <string>

namespace {

constexpr unsigned kAuditWidth = 1280;
constexpr unsigned kAuditHeight = 720;

std::optional<nuski::gfx::FontFace> loadUiFont() {
    if (const auto system = nuski::gfx::defaultSystemFont()) {
        if (auto face = nuski::gfx::FontFace::loadFile(system->path, system->face_index)) {
            return face;
        }
    }
    for (const auto& candidate : nuski::gfx::discoverSystemFonts()) {
        if (auto face = nuski::gfx::FontFace::loadFile(candidate.path, candidate.face_index)) {
            return face;
        }
    }
    return std::nullopt;
}

std::unique_ptr<nuski::ui::OverlayStack> buildUi(
    nuski::Observable<int>& count,
    nuski::Observable<bool>& enabled,
    const nuski::Computed<std::string>& summary) {
    using namespace nuski::ui;

    Button* increment = nullptr;
    Label* status = nullptr;
    auto root = std::make_unique<OverlayStack>();
    root->semanticId = "app/root";
    root->accessibleName = "__APP_NAME__";
    root->add(
        dsl::col(
            dsl::label("__APP_NAME__", 24.0f).id("app/title"),
            dsl::label("A reactive Nuski starter", 14.0f, true).id("app/subtitle"),
            dsl::label().id("app/summary").ref(status),
            dsl::row(
                dsl::toggle("Enabled").id("app/enabled").bind(enabled),
                dsl::button("Increment", ButtonVariant::Primary)
                    .id("app/increment")
                    .ref(increment)
            ).gap(12.0f)
        ).id("app/body").gap(12.0f).padding(24.0f).build()
    );

    increment->keep(increment->clicked.connect([&count] {
        nuski::ReactiveBatch batch;
        count.set(count.get() + 1);
    }));
    status->keep(bindObservable(summary, nuski::WeakRef<Label>(*status),
                                [](Label& label, const std::string& text) {
                                    label.accessibleName = text;
                                }));
    return root;
}

int missingFont() {
    std::cerr << "__APP_TARGET__: no usable system font found\n";
    return 2;
}

int runHeadlessAudit() {
    auto font = loadUiFont();
    if (!font) {
        return missingFont();
    }

    nuski::Observable<int> count(0);
    nuski::Observable<bool> enabled(true);
    auto summary = nuski::makeComputed([&count] {
        return "Count: " + std::to_string(count.get());
    }, count);
    auto root = buildUi(count, enabled, summary);
    nuski::ui::UiContext context(std::move(*font));

    nuski::agent::AgentBridge bridge(*root, context, kAuditWidth, kAuditHeight);
    if (!bridge.settle()) {
        std::cerr << "__APP_TARGET__: headless frame did not settle\n";
        return 2;
    }
    const auto snapshot = bridge.committedSnapshot();
    if (!snapshot) {
        std::cerr << "__APP_TARGET__: semantic snapshot unavailable\n";
        return 2;
    }

    const nuski::gfx::SoftwareBackend& pixels = bridge.pixels();
    const auto report = nuski::agent::auditPassive(
        bridge.committedFrame(), *snapshot, pixels.pixels(), pixels.width(), pixels.height(), &context);
    std::cout << report.toJson().serialize(2) << '\n';
    return report.passed ? 0 : 1;
}

void paintWindow(nuski::window::Window& window,
                 nuski::window::Presenter& presenter,
                 nuski::ui::UiContext& context,
                 nuski::ui::Widget& root) {
    context.scale = window.scale();
    nuski::gfx::DrawList frame;
    context.RenderFrame(root, frame, static_cast<float>(window.logicalWidth()),
                        static_cast<float>(window.logicalHeight()), window.scale());
    (void)presenter.resize(window.physicalWidth(), window.physicalHeight(), window.scale());
    (void)presenter.present(frame, context.glyphs.atlas, context.sprites.atlas,
                            nuski::ui::UiContext::rgba(context.theme.window));
}

int runWindowed() {
    auto font = loadUiFont();
    if (!font) {
        return missingFont();
    }

    nuski::EventLoop loop;
    nuski::window::WindowConfig config;
    config.title = "__APP_NAME__";
    config.appId = "__APP_TARGET__";
    config.width = 800;
    config.height = 520;
    config.renderer = nuski::window::RendererPolicy::Software;
    auto window = nuski::window::Window::createNative(config, loop);
    if (!window) {
        std::cerr << "__APP_TARGET__: unable to create a native window\n";
        return 2;
    }
    auto presenter = nuski::window::createSoftwarePresenter(window->surfaceHandle());
    if (!presenter) {
        std::cerr << "__APP_TARGET__: unable to create a software presenter\n";
        return 2;
    }

    nuski::Observable<int> count(0);
    nuski::Observable<bool> enabled(true);
    auto summary = nuski::makeComputed([&count] {
        return "Count: " + std::to_string(count.get());
    }, count);
    auto root = buildUi(count, enabled, summary);
    nuski::ui::UiContext context(std::move(*font), nuski::themeTokens(), &loop);
    context.window = window.get();
    context.presenter = presenter.get();

    window->setEventCallback([&](const nuski::window::InputEvent& event) {
        if (std::holds_alternative<nuski::window::CloseEvent>(event)) {
            loop.quit();
            return;
        }
        (void)context.dispatch(*root, event);
        paintWindow(*window, *presenter, context, *root);
    });
    window->show();
    paintWindow(*window, *presenter, context, *root);
    loop.run();
    return 0;
}

void printUsage() {
    std::cout << "Usage: __APP_TARGET__ [--headless-audit]\n";
}

} // namespace

int main(int argc, char** argv) {
    nuski::CliParser parser;
    parser.addFlag("headless-audit");
    const auto cli = parser.parse(argc, argv);
    if (!cli) {
        std::cerr << "__APP_TARGET__: " << cli.error << '\n';
        printUsage();
        return 2;
    }
    if (cli.helpRequested()) {
        printUsage();
        return 0;
    }
    if (!cli.positionals.empty()) {
        std::cerr << "__APP_TARGET__: unexpected positional argument\n";
        printUsage();
        return 2;
    }
    if (cli.has("headless-audit")) {
        return runHeadlessAudit();
    }
    return runWindowed();
}
