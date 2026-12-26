// SPDX-License-Identifier: MIT-0
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/audits.h>
#include <nuski/core/cli.h>
#include <nuski/core/reactive.h>
#include <nuski/app/application.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/dsl.h>

#include <iostream>
#include <memory>
#include <string>

namespace {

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

int audit(nuski::app::WindowSession& session) {
    auto& context = session.context();
    nuski::agent::AgentBridge bridge(session.root(), context, 1280, 720);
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

int run(bool headless) {
    nuski::Observable<int> count(0);
    nuski::Observable<bool> enabled(true);
    auto summary = nuski::makeComputed([&count] {
        return "Count: " + std::to_string(count.get());
    }, count);
    nuski::app::Application app;
    auto config = nuski::app::defaultWindowConfig();
    config.title = "__APP_NAME__";
    config.appId = "__APP_TARGET__";
    config.width = headless ? 1280 : 800;
    config.height = headless ? 720 : 520;
    auto root = buildUi(count, enabled, summary);
    const auto handle = headless ? app.createHeadless(std::move(root), config)
                                 : app.createWindow(std::move(root), config);
    auto* session = app.session(handle);
    if (!session) {
        std::cerr << "__APP_TARGET__: " << app.lastError() << '\n';
        return 2;
    }
    if (headless) return audit(*session);
    app.run();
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
    return run(cli.has("headless-audit"));
}
