// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "plots.h"

#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/audits.h>
#include <nuski/app/application.h>
#include <nuski/core/fs.h>
#include <nuski/core/process.h>
#include <nuski/core/task_scope.h>
#include <nuski/ui/overlays.h>
#include <nuski/window/window.h>

#include <iostream>
#include <stdexcept>
#include <string_view>

namespace workbench {
namespace {
namespace fs = std::filesystem;
constexpr unsigned width = 1180, height = 820;

struct Run {
    std::string label;
    Report data;
};

struct Options {
    std::vector<fs::path> files;
    fs::path screenshot, exportCsv;
    bool audit{}, stdio{};
};

Options options(int argc, char** argv) {
    Options args;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--headless-audit") args.audit = true;
        else if (arg == "--agent-stdio") args.stdio = true;
        else if (i + 1 == argc) throw std::runtime_error("Missing filename or unknown flag " + arg);
        else if (arg == "--report") args.files.emplace_back(argv[++i]);
        else if (arg == "--screenshot") args.screenshot = argv[++i];
        else if (arg == "--csv") args.exportCsv = argv[++i];
        else throw std::runtime_error("Unknown flag " + arg);
    }
    return args;
}

std::string modeLabel(const Report& data) {
    if (data.metal) return "  /  Metal  /  ";
    return data.desktop ? "  /  Desktop  /  " : "  /  Offscreen  /  ";
}

void addMetalRuns(std::vector<Run>& runs) {
    const auto folder = fs::path(BENCH_ROOT);
    for (const auto& file : {folder / "build/metal-compare/metal.json",
                             folder / "benchmarks/results/metal/macos-arm64.json"}) {
        if (!fs::is_regular_file(file)) continue;
        try {
            runs.push_back({file.stem() == "metal" ? "Local Metal" : "M4 Metal", loadReport(file)});
        } catch (const std::exception& e) {
            std::cerr << file << " omitted. " << e.what() << '\n';
        }
    }
}

std::vector<Run> readRuns(const Options& args) {
    std::vector<Run> runs;
    for (const auto& path : args.files) runs.push_back({path.stem().string(), loadReport(path)});
    if (!runs.empty()) return runs;
    for (bool desktop : {true, false}) {
        const auto local = fs::path(BENCH_BUILD) / (desktop ? "desktop.json" : "comparison.json");
        if (fs::exists(local)) runs.push_back({"Local", loadReport(local)});
        auto folder = fs::path(BENCH_ROOT) / "benchmarks/results";
        if (desktop) folder /= "desktop";
        for (const auto* filename : {"linux-x64.json", "macos-arm64.json", "windows-x64.json"}) {
            if (!fs::is_regular_file(folder / filename)) continue;
            auto data = loadReport(folder / filename);
            runs.push_back({data.system, std::move(data)});
        }
    }
    addMetalRuns(runs);
    if (runs.empty()) throw std::runtime_error("Run scripts/benchmark.py first or pass --report FILE");
    return runs;
}

enum class Suite { Desktop, Offscreen, Metal };

Report measureLocal(Suite suite) {
    core::ProcessSpec job;
    job.executable = BENCH_PYTHON;
    job.workingDirectory = BENCH_ROOT;
    job.arguments = {"scripts/benchmark.py", "--available", "--build-dir", BENCH_BUILD};
    if (suite == Suite::Metal) job.arguments = {"scripts/benchmark_metal.py"};
    if (suite == Suite::Offscreen) job.arguments.insert(job.arguments.end(), {"--suite", "offscreen"});
    job.timeoutMs = 600000;
    std::string error;
    auto done = core::Process::exec(job, &error);
    if (!done) throw std::runtime_error(error);
    if (done->timedOut) throw std::runtime_error("Local measurement timed out");
    if (done->exitCode != 0) throw std::runtime_error(done->stderrData);
    if (suite == Suite::Metal) return loadReport(fs::path(BENCH_ROOT) / "build/metal-compare/metal.json");
    return loadReport(fs::path(BENCH_BUILD) / (suite == Suite::Desktop ? "desktop.json" : "comparison.json"));
}

FlexBox& toolbar(Widget& parent, const char* id) {
    auto& row = parent.emplace<FlexBox>(Direction::Row, 10.f);
    row.semanticId = id;
    row.align = Align::Center;
    row.flexShrink = 0;
    return row;
}

void spacer(Widget& parent) {
    parent.emplace<Widget>().flexGrow = 1;
}

class Workbench final : public OverlayStack {
    ThreadPool& pool_;
    EventLoop& loop_;
    std::vector<Run> runs_;
    std::size_t current_{}, selected_{ids.size()};
    MenuButton *machine_{}, *filter_{};
    SegmentedControl *scene_{}, *metric_{}, *panel_{}, *resources_{};
    SegmentedControl* metal_{};
    Button *run_{}, *diagnostic_{}, *runMetal_{};
    Label *title_{}, *hint_{}, *history_{};
    Label *info_{}, *status_{}, *caption_{};
    Panel* summary_{};
    Ranking* ranking_{};
    canvas::ChartView* chart_{};

    const Report& report() const { return runs_[current_].data; }

    void notify(std::string message) {
        status_->accessibleName = std::move(message);
        requestFrame();
    }

    void details(bool process) {
        const auto& r = report();
        if (!r.desktop) return;
        hint_->accessibleName = process ? "Medians   ·   Root process only" : "Different callbacks   ·   Fixed row order";
        if (process) {
            notify("First callback from launch   ·   Active CPU, 100% per core   ·   Resident memory at end of animation   ·   Excludes helper processes");
            return;
        }
        const std::string rate = r.refreshHz ? "   ·   " + decimal(r.refreshHz) + " Hz" : "";
        std::string focus = "Callback intervals include pacing and do not measure display latency";
        for (const auto& row : r.rows)
            if (row.id == selected_) focus = std::string(names[row.id]) + "   ·   " + row.endpoint;
        notify(r.size + rate + "   ·   Visible windows   ·   " + focus);
    }

    std::size_t metalView() {
        if (!report().metal) return 0;
        const auto index = metal_->currentIndex();
        constexpr std::array explanations{
            "GPU time from command start to completion",
            "Host elapsed time before commit, excluding the drawable wait",
            "Time spent acquiring a Metal drawable",
            "Frame start to presentation, excluding any scheduling delay before the frame"};
        const bool ms = report().milliseconds(index);
        history_->accessibleName = ms ? "Sample history  /  ms" : "Sample history  /  µs";
        chart_->accessibleName = explanations[index];
        notify(report().size + "   ·   Display sync on   ·   " + explanations[index]);
        return index;
    }

    void redraw() {
        auto index = scene_->currentIndex();
        const bool process = report().desktop && panel_->currentIndex() == 1;
        metric_->visible = !process;
        resources_->visible = process;
        details(process);
        const auto view = metalView();
        ranking_->update(report(), index, (process ? resources_ : metric_)->currentIndex(), process, view);
        plot(*chart_, report(), index, selected_, view);
        filter_->accessibleName = selected_ == ids.size() ? allLabel() : report().labels()[selected_];
        requestFrame();
    }

    void choose(std::size_t index) {
        if (index >= runs_.size()) return;
        current_ = index;
        selected_ = ids.size();
        const auto& r = report();
        // Give the trace the extra height when only a subset of probes is built.
        summary_->flexGrow = r.rows.size() == ids.size() ? 1.f : 0.f;
        ranking_->preferred.height = 28.f + 46.f * float(r.rows.size());
        machine_->accessibleName = runs_[current_].label;
        info_->accessibleName = r.cpu + "   /   " + r.compiler + "   /   " + r.utc.substr(0, 10);
        describe(r);
        redraw();
    }

    const char* allLabel() const { return report().metal ? "All paths" : "All frameworks"; }

    void describe(const Report& r) {
        const auto n = std::to_string(r.rounds);
        title_->visible = !r.desktop && !r.metal;
        metal_->visible = r.metal;
        if (runMetal_) runMetal_->visible = r.metal;
        panel_->visible = r.desktop;
        history_->accessibleName = r.desktop ? "Sample history  /  ms" : "Sample history  /  µs";
        if (r.metal) {
            hint_->accessibleName = "Metal   ·   Lower is faster";
            caption_->accessibleName = std::to_string(r.rounds * 120) + " frames per path   ·   " + n + (r.rounds == 1 ? " run" : " runs");
        } else if (r.desktop) {
            caption_->accessibleName = std::to_string(r.rounds * 120) + " intervals   ·   " + n + " runs";
            chart_->accessibleName = "Desktop callback intervals in milliseconds";
        } else {
            title_->accessibleName = "Offscreen";
            hint_->accessibleName = "CPU-readable pixels   ·   Lower is faster";
            caption_->accessibleName = std::to_string(r.rounds * 25) + " batches   ·   16 frames per batch";
            chart_->accessibleName = "Microseconds per frame by batch";
            notify("960 × 600 RGBA   ·   Full redraw   ·   " + n +
                   " rounds   ·   Two reference frames per scene   ·   Times exclude display presentation");
        }
    }

    void accept(std::string label, Report data) {
        runs_.push_back({std::move(label), std::move(data)});
        choose(runs_.size() - 1);
    }

    void open() {
        window::FileDialogOptions opts;
        opts.title = "Open benchmark report";
        opts.filters = {{"JSON reports", {"json"}}};
        (void)window::openFileDialogAsync(pool_, loop_, WeakRef<Workbench>(*this), std::move(opts),
            [](Workbench& ui, std::vector<std::string> paths) {
                if (paths.empty()) return;
                try {
                    const auto file = fs::path(paths.front());
                    ui.accept(file.stem().string(), loadReport(file));
                } catch (const std::exception& ex) {
                    ui.notify("Cannot open report. " + std::string(ex.what()));
                }
            });
    }

    void save() {
        window::FileDialogOptions opts;
        opts.title = "Export all scenes and samples";
        opts.defaultName = "comparison.csv";
        opts.filters = {{"CSV", {"csv"}}};
        (void)window::saveFileDialogAsync(pool_, loop_, WeakRef<Workbench>(*this), std::move(opts),
            [bytes = csv(report())](Workbench& ui, std::optional<std::string> path) {
                if (!path) return;
                std::string error;
                ui.notify(core::AtomicFile::write(*path, bytes, &error) ? "CSV exported" : error);
            });
    }

    void start() { startSuite(Suite::Desktop, run_); }
    void diagnostic() { startSuite(Suite::Offscreen, diagnostic_); }
    void runMetal() { startSuite(Suite::Metal, runMetal_); }

    void startSuite(Suite suite, Button* button) {
        if (run_->loading() || diagnostic_->loading() || (runMetal_ && runMetal_->loading())) return;
        button->setLoading(true);
        notify("Running five rounds on this computer. Keep other applications idle for accurate timing.");
        (void)tasks().run(pool_, loop_, "benchmark", [suite](TaskStopToken, auto) { return measureLocal(suite); },
            [this, button](Report data) {
                button->setLoading(false);
                accept("Local", std::move(data));
                if (report().metal) return notify("Saved metal.json   ·   Five Metal configurations");
                const auto n = report().rows.size();
                notify(std::string(report().desktop ? "Saved desktop.json" : "Saved comparison.json") + "   ·   " + std::to_string(n) +
                       (n == 1 ? " framework" : " frameworks") +
                       (n < ids.size() ? "   ·   Build all five with scripts/benchmark.py --all" : ""));
            },
            [this, button](std::exception_ptr error) {
                button->setLoading(false);
                try { std::rethrow_exception(error); }
                catch (const std::exception& ex) { notify("Run failed. " + std::string(ex.what())); }
            });
    }

    Button& action(FlexBox& row, const char* title, const char* id, void (Workbench::*fn)(),
                   ButtonVariant variant = ButtonVariant::Tonal) {
        auto& button = row.emplace<Button>(title, variant);
        button.semanticId = id;
        button.keep(button.clicked.connect(WeakRef<Workbench>(*this), [fn](Workbench& ui) { (ui.*fn)(); }));
        return button;
    }

    void heading(FlexBox& body) {
        auto& bar = toolbar(body, "bench/actions");
        bar.emplace<Brand>();
        action(bar, "Open report", "bench/open", &Workbench::open);
        action(bar, "Export CSV", "bench/export", &Workbench::save);
        diagnostic_ = &action(bar, "Offscreen", "bench/offscreen", &Workbench::diagnostic);
        diagnostic_->states.enabled = BENCH_RELEASE;
        diagnostic_->tooltip = "Run the offscreen pixel diagnostics";
        run_ = &action(bar, "Run desktop", "bench/run", &Workbench::start, ButtonVariant::Primary);
        run_->states.enabled = BENCH_RELEASE;
        run_->tooltip = BENCH_RELEASE ? "Run all probes built here. Use scripts/benchmark.py --all to build all five."
                                      : "Use scripts/benchmark.py to build a Release workbench and run local comparisons.";
        auto& options = toolbar(body, "bench/options");
        machine_ = &options.emplace<MenuButton>("Machine", [this](PopupMenu& menu) {
            for (std::size_t i = 0; i < runs_.size(); ++i) {
                const auto& r = runs_[i];
                menu.addItem(std::to_string(i), r.label + modeLabel(r.data) + r.data.cpu + "   /   " +
                             r.data.utc.substr(11, 8), true, i == current_);
            }
        });
        machine_->semanticId = "bench/machine";
        machine_->preferred.width = 148;
        machine_->keep(machine_->triggered.connect(WeakRef<Workbench>(*this),
            [](Workbench& ui, const std::string& key) { ui.choose(std::stoul(key)); }));
        info_ = &options.emplace<Label>("", 13.f, true);
        info_->semanticId = "bench/system";
        info_->flexGrow = 1;
        info_->allowElide = true;
        scene_ = &selector(options, {"60 tiles", "320 bars", "960 tiles"}, "bench/scene", "Scene", 2);
    }

    SegmentedControl& selector(FlexBox& bar, std::vector<std::string> labels,
                               const char* id, const char* title, std::size_t index) {
        auto& select = bar.emplace<SegmentedControl>(std::move(labels), index);
        select.semanticId = id;
        select.accessibleName = title;
        select.flexShrink = 0;
        select.keep(select.changed.connect(WeakRef<Workbench>(*this),
            [](Workbench& ui, std::size_t) { ui.redraw(); }));
        return select;
    }

    void comparison(FlexBox& body) {
        auto& panel = body.emplace<Panel>();
        summary_ = &panel;
        panel.semanticId = "bench/summary";
        auto& bar = toolbar(panel, "bench/rank-options");
        panel_ = &selector(bar, {"Cadence", "Process"}, "bench/panel", "Desktop statistics", 0);
        metal_ = &selector(bar, {"GPU", "Host", "Wait", "Frame age"}, "bench/metal", "Metal timing", 0);
        auto& title = bar.emplace<Label>("Offscreen", 18.f);
        title_ = &title;
        title.semanticId = "bench/summary/title";
        title.minSize.width = 104;
        auto& hint = bar.emplace<Label>("", 13.f, true);
        hint_ = &hint;
        hint.allowElide = true;
        hint.semanticId = "bench/summary/hint";
        hint.minSize.width = 115;
        spacer(bar);
#ifdef __APPLE__
        runMetal_ = &action(bar, "Run Metal", "bench/run-metal", &Workbench::runMetal);
        runMetal_->tooltip = "Build Dear ImGui and Nuski probes, then run five rounds on the visible display";
#endif
        metric_ = &selector(bar, {"Median", "P95", "P99"}, "bench/metric", "Scale bars by", 0);
        resources_ = &selector(bar, {"First", "CPU", "RSS"}, "bench/resources", "Scale process bars by", 0);
        ranking_ = &panel.emplace<Ranking>();
    }

    void traces(FlexBox& body) {
        auto& panel = body.emplace<Panel>();
        panel.semanticId = "bench/traces";
        panel.flexGrow = 1;
        auto& bar = toolbar(panel, "bench/chart-options");
        auto& title = bar.emplace<Label>("Sample history  /  µs", 18.f);
        history_ = &title;
        title.semanticId = "bench/traces/title";
        title.minSize.width = 185;
        caption_ = &bar.emplace<Label>("", 13.f, true);
        caption_->semanticId = "bench/samples";
        caption_->flexGrow = 1;
        caption_->allowElide = true;
        filter_ = &bar.emplace<MenuButton>("All frameworks", [this](PopupMenu& menu) {
            menu.addItem("all", allLabel(), true, selected_ == ids.size());
            for (const auto& row : report().rows)
                menu.addItem(report().keys()[row.id], report().labels()[row.id], true, selected_ == row.id);
        });
        filter_->semanticId = "bench/filter";
        filter_->preferred.width = 165;
        filter_->keep(filter_->triggered.connect(WeakRef<Workbench>(*this),
            [](Workbench& ui, const std::string& key) {
                const auto& keys = ui.report().keys();
                ui.selected_ = std::size_t(std::find(keys.begin(), keys.end(), key) - keys.begin());
                ui.redraw();
            }));
        action(bar, "Reset zoom", "bench/reset", &Workbench::redraw);
        chart_ = &panel.emplace<canvas::ChartView>();
        chart_->semanticId = "bench/chart";
        chart_->accessibleName = "Microseconds per frame by batch";
        chart_->tooltip = "Hover for values, drag to pan or use the wheel to zoom";
        chart_->preferred = {700, 191};
        chart_->flexGrow = 1;
    }

public:
    Workbench(ThreadPool& pool, EventLoop& loop, std::vector<Run> runs)
        : pool_(pool), loop_(loop), runs_(std::move(runs)) {
        semanticId = "bench/root";
        auto& body = emplace<FlexBox>(Direction::Column, 14.f, 22.f);
        body.semanticId = "bench/body";
        heading(body);
        comparison(body);
        traces(body);
        status_ = &body.emplace<Label>("", 12.f, true);
        status_->semanticId = "bench/status";
        status_->allowElide = true;
        status_->flexShrink = 0;
        choose(0);
    }
};

int headless(app::WindowSession& session, const Options& args) {
    agent::AgentBridge bridge(session.root(), session.context(), width, height);
    if (!bridge.settle()) throw std::runtime_error("UI did not settle");
    if (!args.screenshot.empty() && !bridge.screenshot(args.screenshot))
        throw std::runtime_error("Could not write screenshot");
    if (args.stdio) bridge.serveStdio(std::cin, std::cout);
    if (!args.audit) return 0;
    const auto audit = bridge.auditPassive();
    std::cout << audit.toJson().serialize() << '\n';
    return audit.passed ? 0 : 1;
}

int launch(const Options& args) {
    auto runs = readRuns(args);
    if (!args.exportCsv.empty() && !core::AtomicFile::write(args.exportCsv, csv(runs.front().data)))
        throw std::runtime_error("CSV export failed");
    const bool batch = args.audit || args.stdio || !args.screenshot.empty() || !args.exportCsv.empty();
    ThreadPool pool(2);
    app::Application app;
    auto config = app::defaultWindowConfig();
    config.title = "Nuski Benchmark Workbench";
    config.appId = "nuski-bench";
    config.width = width;
    config.height = height;
    config.minWidth = 930;
    config.minHeight = 740;
    config.visible = false;
    auto root = std::make_unique<Workbench>(pool, app.loop(), std::move(runs));
    auto handle = batch ? app.createHeadless(std::move(root), config) : app.createWindow(std::move(root), config);
    auto* session = app.session(handle);
    if (!session) throw std::runtime_error(app.lastError());
    session->context().followSystemTheme = false;
    session->context().setTheme(palette());
    if (batch) return headless(*session, args);
    session->show();
    app.run();
    return 0;
}
} // namespace
} // namespace workbench

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << "nuski_bench [--report FILE]... [--csv FILE] [--screenshot PNG] [--headless-audit] [--agent-stdio]\n"
                     "Open a native workbench or export and audit the first selected report.\n";
        return 0;
    }
    try {
        return workbench::launch(workbench::options(argc, argv));
    } catch (const std::exception& ex) {
        std::cerr << "nuski_bench: " << ex.what() << '\n';
        return 2;
    }
}
