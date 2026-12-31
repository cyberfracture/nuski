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
#include <optional>
#include <stdexcept>
#include <string_view>

namespace workbench {
namespace {
namespace fs = std::filesystem;
constexpr unsigned width = 1180, height = 820;

struct Run {
    std::string label;
    Report data;
    const char* shortcut{};
    Button* button{};
    std::optional<std::size_t> alternate{};
    bool highPerformance{};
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
    if (data.d3d) return "  /  D3D12  /  ";
    if (data.metal) return "  /  Metal  /  ";
    return data.desktop ? "  /  Desktop  /  " : "  /  Offscreen  /  ";
}

void addMetalRuns(std::vector<Run>& runs) {
    const auto folder = fs::path(BENCH_ROOT);
    for (const auto& file : {folder / "build/metal-compare/metal.json",
                             folder / "benchmarks/results/metal/macos-arm64.json"}) {
        if (!fs::is_regular_file(file)) continue;
        try {
            if (file.stem() == "metal") runs.push_back({"Local Metal", loadReport(file)});
            else runs.push_back({"M4 Metal", loadReport(file), "bench/m4-metal"});
        } catch (const std::exception& e) {
            std::cerr << file << " omitted. " << e.what() << '\n';
        }
    }
}

void addWindowsRuns(std::vector<Run>& runs, const fs::path& folder) {
    struct Reference { const char *dir, *suffix, *label, *id; };
    constexpr Reference windows[]{
        {"desktop", "-qt-d3d12.json", "Qt D3D12", "bench/qt-d3d12"},
        {"desktop", "-qt-d3d11.json", "Qt D3D11", "bench/qt-d3d11"},
        {"d3d12", "-gpu.json", "GPU trace", "bench/d3d12-gpu"},
        {"d3d12", "-stability.json", "20-run check", "bench/d3d12-stability"},
        {"d3d12", "-continuous.json", "Sustained", nullptr}
    };
    for (const auto& entry : windows) {
        const auto first = runs.size();
        for (bool high : {false, true}) {
            const auto file = folder / entry.dir / (std::string(high ? "windows-rtx" : "windows") + entry.suffix);
            if (!fs::is_regular_file(file)) continue;
            try {
                runs.push_back({entry.label, loadReport(file), entry.id});
                runs.back().highPerformance = high;
            } catch (const std::exception& e) {
                std::cerr << file << " omitted. " << e.what() << '\n';
            }
        }
        if (runs.size() == first + 2) {
            runs[first].alternate = first + 1;
            runs.back().alternate = first;
            runs.back().shortcut = nullptr;
        }
    }
}

void addQtControls(std::vector<Run>& runs, const fs::path& folder) {
    for (const std::string api : {"11", "12"}) {
        const auto file = folder / ("basic-windows-rtx-qt-d3d" + api + ".json");
        if (!fs::is_regular_file(file)) continue;
        try {
            runs.push_back({"Qt basic D3D" + api, loadReport(file)});
            runs.back().highPerformance = true;
        } catch (const std::exception& e) {
            std::cerr << file << " omitted. " << e.what() << '\n';
        }
    }
}

void addReferences(std::vector<Run>& runs, bool desktop) {
    auto folder = fs::path(BENCH_ROOT) / "benchmarks/results";
    if (desktop) {
        addWindowsRuns(runs, folder);
        folder /= "desktop";
        addQtControls(runs, folder);
    }
    for (const auto* filename : {"linux-x64.json", "macos-arm64.json", "windows-x64.json"}) {
        if (!fs::is_regular_file(folder / filename)) continue;
        auto data = loadReport(folder / filename);
        auto label = data.system;
        if (desktop && data.rows.size() == ids.size()) label += " 5-way";
        runs.push_back({std::move(label), std::move(data)});
    }
}

std::vector<Run> readRuns(const Options& args) {
    std::vector<Run> runs;
    for (const auto& path : args.files) runs.push_back({path.stem().string(), loadReport(path)});
    if (!runs.empty()) return runs;
    for (bool desktop : {true, false}) {
        const auto local = fs::path(BENCH_BUILD) / (desktop ? "desktop.json" : "comparison.json");
        if (fs::exists(local)) runs.push_back({"Local", loadReport(local)});
        addReferences(runs, desktop);
    }
    addMetalRuns(runs);
    const auto trace = fs::path(BENCH_ROOT) / "build/d3d12-compare/d3d12.json";
    if (fs::is_regular_file(trace)) runs.push_back({"Local D3D12", loadReport(trace)});
    if (runs.empty()) throw std::runtime_error("Run scripts/benchmark.py first or pass --report FILE");
    return runs;
}

enum class Suite { Desktop, Offscreen, Metal, D3d };

fs::path localReport(Suite suite) {
    if (suite == Suite::Metal) return fs::path(BENCH_ROOT) / "build/metal-compare/metal.json";
    if (suite == Suite::D3d) return fs::path(BENCH_ROOT) / "build/d3d12-compare/d3d12.json";
    return fs::path(BENCH_BUILD) / (suite == Suite::Desktop ? "desktop.json" : "comparison.json");
}

Report measureLocal(Suite suite, std::string preference) {
    core::ProcessSpec job;
    job.executable = BENCH_PYTHON;
    job.workingDirectory = BENCH_ROOT;
    job.arguments = {"scripts/benchmark.py", "--available", "--build-dir", BENCH_BUILD};
    if (suite == Suite::D3d) {
        job.arguments = {"scripts/benchmark_d3d12.py"};
        if (fs::is_regular_file(localReport(suite).parent_path() / "d3d12-build.json"))
            job.arguments.push_back("--run-only");
    }
    if (suite == Suite::Metal) job.arguments = {"scripts/benchmark_metal.py"};
    if (suite == Suite::Offscreen) job.arguments.insert(job.arguments.end(), {"--suite", "offscreen"});
    if (!preference.empty()) job.arguments.insert(job.arguments.end(), {"--gpu", preference});
    job.timeoutMs = 600000;
    std::string error;
    auto done = core::Process::exec(job, &error);
    if (!done) throw std::runtime_error(error);
    if (done->timedOut) throw std::runtime_error("Local measurement timed out");
    if (done->exitCode != 0) throw std::runtime_error(done->stderrData);
    return loadReport(localReport(suite));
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
    SegmentedControl *metal_{}, *d3d_{}, *gpu_{}, *historyMode_{};
    Button *run_{}, *diagnostic_{}, *runTrace_{}, *peak_{};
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

    std::string tailSummary(const Row& row, std::size_t scene) const {
        const auto& sample = row.data[scene];
        const auto& values = sample.samples;
        const auto peak = *std::max_element(values.begin(), values.end());
        std::string summary = std::string(names[row.id]) + "   ·   P99 " + decimal(sample.time[2] / 1000., 3) +
                              " ms   ·   Max " + decimal(peak / 1000., 3) + " ms";
        if (report().refreshHz > 0) {
            const double period = 1e6 / report().refreshHz;
            const auto count = std::count_if(values.begin(), values.end(), [period](double us) { return us > period; });
            summary += "   ·   " + std::to_string(count) + " of " + std::to_string(values.size()) +
                       " intervals over one refresh period (" + decimal(period / 1000., 2) + " ms)";
        }
        return summary;
    }

    void details(bool process) {
        const auto& r = report();
        if (!r.desktop) return;
        hint_->accessibleName = process ? "Medians   ·   Root process only" : comparisonHint(r);
        if (process) {
            notify("First callback from launch   ·   Active CPU, 100% per core   ·   Resident memory at end of animation   ·   Excludes helper processes");
            return;
        }
        if (metric_->currentIndex() == 2 || !r.continuous.empty())
            return notify(tailSummary(focusRow(), scene_->currentIndex()));
        const std::string rate = r.refreshHz ? "   ·   " + decimal(r.refreshHz) + " Hz" : "";
        std::string focus = "Callback intervals include pacing and do not measure display latency";
        for (const auto& row : r.rows)
            if (row.id == selected_) focus = std::string(names[row.id]) + "   ·   " + row.endpoint;
        notify(r.size + rate + "   ·   Visible windows   ·   " + focus);
    }

    std::string difference(const Report& r) const {
        const auto scene = scene_->currentIndex(), metric = metric_->currentIndex();
        const double ratio = r.rows.front().data[scene].time[metric] / r.rows.back().data[scene].time[metric];
        if (ratio == 1.) return "Equal";
        const auto percent = decimal((ratio < 1. ? 1. - ratio : ratio - 1.) * 100.);
        return percent + "% " + (ratio < 1. ? "shorter" : "longer");
    }

    std::string comparisonHint(const Report& r) const {
        if (!r.continuous.empty()) return "8 cycles per launch   ·   Includes startup and scene changes";
        if (r.rows.size() == 1) return "Nuski only   ·   " + std::to_string(r.rounds) + " runs";
        if (r.rows.size() == 2 && r.rows.back().id == 1)
            return "Nuski vs Qt   ·   " + difference(r) + "   ·   Different callbacks";
        return "Different callbacks   ·   Fixed row order";
    }

    std::size_t d3dView() {
        constexpr std::array descriptions{
            "GPU time for clear and draw", "Elapsed time until a DXGI frame slot is ready",
            "CPU time inside Present", "Callback intervals with GPU tracing enabled"};
        const auto view = d3d_->currentIndex();
        hint_->accessibleName = view ? "D3D12   ·   Nuski only" : "Auto vs general   ·   " + difference(report());
        chart_->accessibleName = descriptions[view];
        notify(report().size + "   ·   Nuski only   ·   " + descriptions[view] + "   ·   3 rendering paths");
        return view;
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

    const Row& focusRow() const {
        for (const auto& row : report().rows)
            if (row.id == selected_) return row;
        return report().rows.front();
    }

    std::string frameTimes(const Row& row, std::size_t scene, std::size_t sample) const {
        const auto us = [&](std::size_t view) { return row.samples(scene, view).samples[sample]; };
        if (report().desktop) return decimal(us(0) / 1000., 3) + " ms callback interval";
        return "GPU " + decimal(us(0)) + " µs   ·   DXGI " + decimal(us(1)) +
               " µs   ·   Present " + decimal(us(2)) + " µs   ·   Interval " + decimal(us(3)) + " µs";
    }

    void showCycle(const std::vector<double>& values, std::size_t index, const SampleLocation& at) {
        // A scene's samples are separated by two other scenes between cycles.
        // Show only the contiguous segment around the peak, in callback coordinates.
        const auto start = std::max(std::size_t{1}, at.callback / 144 * 144);
        const auto end = (at.callback / 144 + 1) * 144;
        auto points = std::make_shared<std::vector<canvas::Sample>>();
        points->reserve(end - start);
        for (auto n = start; n < end; ++n)
            points->push_back({double(n + 1), values.at(index + n - at.callback) / 1000.});
        chart_->setSeries({{"Nuski", points, UiContext::rgba(colors[0]), canvas::ChartType::Line, 1.8f}});
        const auto x = double(at.callback + 1);
        chart_->setRange({std::max(double(start + 1), x - 12), std::min(double(end), x + 12)});
        caption_->accessibleName = "x = callback number within launch";
        chart_->accessibleName = "Callback intervals in milliseconds" + samplePosition(at);
    }

    void findPeak() {
        if (historyMode_->visible) historyMode_->select(0);
        const auto& row = focusRow();
        const auto scene = scene_->currentIndex();
        const auto view = report().d3d ? d3d_->currentIndex() : 0;
        const auto& values = row.samples(scene, view).samples;
        if (values.empty()) return;
        const auto i = std::size_t(std::max_element(values.begin(), values.end()) - values.begin());
        const auto at = report().locate(scene, i);
        const auto position = std::string(report().labels()[row.id]) + samplePosition(at);
        if (!report().continuous.empty()) {
            showCycle(values, i, at);
            return notify(position + "   ·   " + frameTimes(row, scene, i));
        }
        const double x = double(i + 1);
        chart_->setRange({std::max(double(at.start + 1), x - 12), std::min(double(at.start + at.length), x + 12)});
        notify(position + "   ·   x " + std::to_string(i + 1) + "   ·   " + frameTimes(row, scene, i));
    }

    std::string samplePosition(const SampleLocation& at) const {
        if (report().continuous.empty())
            return "   ·   Run " + std::to_string(at.run + 1) + "   ·   Sample " + std::to_string(at.callback + 1);
        const auto& launch = report().continuous[at.run];
        return "   ·   Launch " + std::to_string(launch.id) + "   ·   Cycle " +
               std::to_string(at.callback / 432 + 1) + "   ·   Callback " + std::to_string(at.callback + 1);
    }

    std::optional<std::size_t> historyMode(bool process) {
        const auto& r = report();
        historyMode_->visible = r.desktop && !process && r.rounds > 1;
        if (!r.desktop) return {};
        if (historyMode_->visible && historyMode_->currentIndex()) {
            constexpr std::array metrics{"Median", "P95", "P99"};
            const std::string label = metrics[metric_->currentIndex()];
            history_->accessibleName = label + " by run  /  ms";
            caption_->accessibleName = r.continuous.empty() ? "120 intervals per run" : "8 cycles per run";
            chart_->accessibleName = label + " per launch in milliseconds";
            return metric_->currentIndex();
        }
        history_->accessibleName = "Sample history  /  ms";
        const auto count = r.rows.front().data[scene_->currentIndex()].samples.size();
        caption_->accessibleName = std::to_string(count) + " intervals   ·   " +
                                   std::to_string(r.rounds) + (r.rounds == 1 ? " run" : " runs");
        chart_->accessibleName = "Desktop callback intervals in milliseconds";
        return {};
    }

    void redraw() {
        auto index = scene_->currentIndex();
        const bool process = panel_->visible && panel_->currentIndex() == 1;
        metric_->visible = !process;
        resources_->visible = process;
        details(process);
        const auto view = report().d3d ? d3dView() : metalView();
        ranking_->update(report(), index, (process ? resources_ : metric_)->currentIndex(), process, view);
        plot(*chart_, report(), index, selected_, view, historyMode(process));
        peak_->visible = report().desktop || report().d3d;
        peak_->tooltip = "Zoom to the highest sample for " + std::string(report().labels()[focusRow().id]);
        filter_->accessibleName = selected_ == ids.size() ? allLabel() : report().labels()[selected_];
        requestFrame();
    }

    void highlight(const Run& selected) {
        if (gpu_ && (selected.alternate || selected.highPerformance))
            gpu_->select(selected.highPerformance ? 1 : 0);
        for (auto& run : runs_)
            if (run.button) run.button->variant = run.button == selected.button ? ButtonVariant::Primary : ButtonVariant::Tonal;
        machine_->accessibleName = selected.button ? "All reports" : selected.label;
        if (!selected.data.continuous.empty()) machine_->accessibleName = "Sustained";
    }

    void choose(std::size_t index) {
        if (index >= runs_.size()) return;
        if (runs_[current_].alternate != index) selected_ = ids.size();
        current_ = index;
        highlight(runs_[index]);
        const auto& r = report();
        // Give the trace the extra height when only a subset of probes is built.
        summary_->flexGrow = r.rows.size() == ids.size() ? 1.f : 0.f;
        ranking_->preferred.height = 28.f + 46.f * float(r.rows.size());
        info_->accessibleName = r.hardware() + "   /   " + r.compiler + "   /   " + r.utc.substr(0, 10);
        describe(r);
        redraw();
    }

    const char* allLabel() const { return report().metal || report().d3d ? "All paths" : "All frameworks"; }

    void describe(const Report& r) {
        const auto n = std::to_string(r.rounds);
        title_->visible = !r.desktop && !r.metal && !r.d3d;
        metal_->visible = r.metal;
        d3d_->visible = r.d3d;
        if (runTrace_) runTrace_->visible = canTrace(r);
        panel_->visible = r.hasProcessSamples();
        history_->accessibleName = r.desktop ? "Sample history  /  ms" : "Sample history  /  µs";
        if (r.metal || r.d3d) {
            if (r.metal) hint_->accessibleName = "Metal   ·   Lower is faster";
            caption_->accessibleName = std::to_string(r.rounds * 120) + " frames per path   ·   " + n + (r.rounds == 1 ? " run" : " runs");
        } else if (!r.desktop) {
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
    static constexpr Suite traceSuite() {
#ifdef _WIN32
        return Suite::D3d;
#else
        return Suite::Metal;
#endif
    }
    static bool canTrace(const Report& report) {
        return traceSuite() == Suite::Metal ? report.metal : report.d3d;
    }
    void runTrace() { startSuite(traceSuite(), runTrace_); }

    void measured(Report data) {
        accept("Local", std::move(data));
        if (report().metal) return notify("Saved metal.json   ·   Five Metal configurations");
        if (report().d3d) return notify("Saved d3d12.json   ·   Three D3D12 rendering paths");
        const auto n = report().rows.size();
        notify(std::string(report().desktop ? "Saved desktop.json" : "Saved comparison.json") + "   ·   " +
               std::to_string(n) + (n == 1 ? " framework" : " frameworks") +
               (n < ids.size() ? "   ·   Build all five with scripts/benchmark.py --all" : ""));
    }

    std::string preference(Suite suite) const {
#ifdef _WIN32
        if (gpu_ && (suite == Suite::Desktop || suite == Suite::D3d))
            return gpu_->currentIndex() ? "high-performance" : "minimum-power";
#else
        (void)suite;
#endif
        return {};
    }

    void startSuite(Suite suite, Button* button) {
        if (run_->loading() || diagnostic_->loading() || (runTrace_ && runTrace_->loading())) return;
        button->setLoading(true);
        notify(suite == Suite::D3d ? "Building the D3D12 trace. Keep the three rounds of test windows visible."
                                   : "Running five rounds on this computer. Keep other applications idle for accurate timing.");
        (void)tasks().run(pool_, loop_, "benchmark", [suite, gpu = preference(suite)](TaskStopToken, auto) {
                return measureLocal(suite, gpu);
            },
            [this, button](Report data) {
                button->setLoading(false);
                measured(std::move(data));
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
        auto& reports = toolbar(body, "bench/reports");
        machineMenu(reports);
        auto& options = shortcuts(reports) ? toolbar(body, "bench/options") : reports;
        info_ = &options.emplace<Label>("", 13.f, true);
        info_->semanticId = "bench/system";
        info_->flexGrow = 1;
        info_->allowElide = true;
        scene_ = &selector(options, {"60 tiles", "320 bars", "960 tiles"}, "bench/scene", "Scene", 2);
    }

    void chooseGpu(std::size_t i, bool high) {
        const auto& run = runs_[i];
        if (run.alternate && high != run.highPerformance) i = *run.alternate;
        if (i != current_) choose(i);
    }

    void gpuSelector(FlexBox& row) {
        const auto first = std::find_if(runs_.begin(), runs_.end(), [](const Run& r) { return r.alternate.has_value(); });
        if (first == runs_.end()) {
            row.emplace<Label>("Windows", 13.f, true).semanticId = "bench/windows";
            return;
        }
        gpu_ = &row.emplace<SegmentedControl>(std::vector<std::string>{"Iris Xe", "RTX 3060"});
        gpu_->semanticId = "bench/gpu";
        gpu_->accessibleName = "Windows reference GPU";
        gpu_->tooltip = "Switch Windows reports. Local Windows runs request minimum power or high performance.";
        gpu_->flexShrink = 0;
        gpu_->keep(gpu_->changed.connect(WeakRef<Workbench>(*this),
            [initial = std::size_t(first - runs_.begin())](Workbench& ui, std::size_t index) {
                ui.chooseGpu(ui.runs_[ui.current_].alternate ? ui.current_ : initial, index != 0);
            }));
    }

    bool shortcuts(FlexBox& row) {
        bool windows = false, any = false;
        for (std::size_t i = 0; i < runs_.size(); ++i) {
            auto& run = runs_[i];
            if (!run.shortcut) continue;
            any = true;
            if (run.data.metal) spacer(row);
            else if (!windows) {
                gpuSelector(row);
                windows = true;
            }
            auto& button = row.emplace<Button>(run.label);
            button.semanticId = run.shortcut;
            button.keep(button.clicked.connect(WeakRef<Workbench>(*this),
                [i](Workbench& ui) { ui.chooseGpu(i, ui.gpu_ && ui.gpu_->currentIndex() != 0); }));
            run.button = &button;
            if (run.alternate) runs_[*run.alternate].button = &button;
        }
        return any;
    }

    void machineMenu(FlexBox& options) {
        machine_ = &options.emplace<MenuButton>("Machine", [this](PopupMenu& menu) {
            for (std::size_t i = 0; i < runs_.size(); ++i) {
                const auto& r = runs_[i];
                menu.addItem(std::to_string(i), r.label + modeLabel(r.data) + r.data.hardware() + "   /   " +
                             r.data.utc.substr(11, 8), true, i == current_);
            }
        });
        machine_->semanticId = "bench/machine";
        machine_->preferred.width = 148;
        machine_->keep(machine_->triggered.connect(WeakRef<Workbench>(*this),
            [](Workbench& ui, const std::string& key) { ui.choose(std::stoul(key)); }));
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
        d3d_ = &selector(bar, {"GPU draw", "DXGI wait", "Present", "Interval"}, "bench/d3d12", "D3D12 timing", 0);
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
#ifdef _WIN32
        runTrace_ = &action(bar, "Run trace", "bench/run-d3d12", &Workbench::runTrace);
        runTrace_->tooltip = "Build a separate D3D12 probe and run all three rendering paths on this display";
#elif defined(__APPLE__)
        runTrace_ = &action(bar, "Run Metal", "bench/run-metal", &Workbench::runTrace);
        runTrace_->tooltip = "Build Dear ImGui and Nuski probes, then run five rounds on the visible display";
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
        historyMode_ = &selector(bar, {"Samples", "By run"}, "bench/history-mode", "History grouping", 0);
        historyMode_->tooltip = "Show each launch’s selected percentile. The table always uses all samples.";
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
        peak_ = &action(bar, "Find peak", "bench/peak", &Workbench::findPeak);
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
