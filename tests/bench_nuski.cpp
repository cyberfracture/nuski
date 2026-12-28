// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "bench_allocations.h"

#include <nuski/a11y/dbus_wire.h>
#include <nuski/agent/audits.h>
#include <nuski/canvas/canvas2d.h>
#include <nuski/canvas/chart_view.h>
#include <nuski/core/event_loop.h>
#include <nuski/core/json.h>
#include <nuski/core/reactive.h>
#include <nuski/core/thread_pool.h>
#include <nuski/core/theme.h>
#include <nuski/gfx/draw_list.h>
#include <nuski/gfx/font.h>
#include <nuski/gfx/painter.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/gfx/text_layout.h>
#include <nuski/gpu/gpu_presenter.h>
#include <nuski/richtext/editor.h>
#include <nuski/store/store.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/item_model.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/semantics.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/ui_context.h>
#include <nuski/ui/virtual_list.h>
#include <nuski/window/software_presenter.h>
#if defined(__linux__)
#include <nuski/a11y/atspi_bridge.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <cerrno>
#include <sys/socket.h>
#include <unistd.h>
#endif

#ifndef NUSKI_TEST_FONT
#define NUSKI_TEST_FONT "tests/fixtures/test_sans.ttf"
#endif

namespace {

using namespace nuski;
using Json = core::JsonValue;

struct BenchConfig {
    bool smoke{false};
    int warmup{3};
    int iterations{25};
};

struct TimingStats {
    double p50_us{};
    double p95_us{};
    double p99_us{};
    std::int64_t iterations{};
};

Json jsonInt(std::uint64_t value) {
    return Json(static_cast<std::int64_t>(value));
}

std::optional<BenchConfig> parseArgs(int argc, char** argv) {
    BenchConfig cfg;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--smoke") {
            cfg.smoke = true;
            cfg.warmup = 1;
            cfg.iterations = 2;
        } else {
            std::cerr << "Unknown argument: " << arg << "\nUsage: bench_nuski [--smoke]\n";
            return std::nullopt;
        }
    }
    return cfg;
}

double percentileUs(const std::vector<double>& sorted, double quantile) {
    if (sorted.empty()) return 0.0;
    const double rank = std::ceil(quantile * static_cast<double>(sorted.size()));
    const auto index = static_cast<std::size_t>(std::max(1.0, rank)) - 1;
    return sorted[std::min(index, sorted.size() - 1)];
}

template <class Fn>
TimingStats runTimed(int warmup, int iterations, Fn&& fn) {
    for (int i = 0; i < warmup; ++i) fn();
    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(iterations));
    for (int i = 0; i < iterations; ++i) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        const auto finish = std::chrono::steady_clock::now();
        samples.push_back(std::chrono::duration<double, std::micro>(finish - start).count());
    }
    std::sort(samples.begin(), samples.end());
    return {percentileUs(samples, 0.50), percentileUs(samples, 0.95),
            percentileUs(samples, 0.99), static_cast<std::int64_t>(iterations)};
}

Json::Object makeTimingObject(const TimingStats& stats) {
    return Json::Object{
        {"p50_us", stats.p50_us},
        {"p95_us", stats.p95_us},
        {"p99_us", stats.p99_us},
        {"iterations", stats.iterations},
    };
}

gfx::FontFace loadBenchFont() {
    auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    if (!face) throw std::runtime_error("Failed to load test font");
    return std::move(*face);
}

ui::Label* buildWidgetTree1k(ui::FlexBox& root) {
    ui::Label* firstLabel = nullptr;
    for (int i = 0; i < 333; ++i) {
        auto& row = root.emplace<ui::FlexBox>(ui::Direction::Row, 6.f, 0.f);
        row.flexShrink = 0.f;
        auto& label = row.emplace<ui::Label>("Item " + std::to_string(i) + " ready");
        label.semanticId = "tree/lbl/" + std::to_string(i);
        if (!firstLabel) firstLabel = &label;
        auto& button = row.emplace<ui::Button>("Open " + std::to_string(i));
        button.semanticId = "tree/btn/" + std::to_string(i);
    }
    return firstLabel;
}

Json::Object benchWrappedEditor(const gfx::FontFace& font, const BenchConfig& cfg) {
    ui::UiContext context(font);
    ui::OverlayStack root;
    gfx::DrawList list;
    std::string text;
    for (int i = 0; i < 100; ++i)
        text += "The quick brown fox jumps over the lazy dog. A second sentence fits on the next line.\n";
    auto& edit = root.emplace<ui::TextEdit>(text);
    edit.wordWrap = true;
    auto frame = [&] { context.RenderFrame(root, list, 360, 210); };
    frame();
    context.focus(&edit);
    edit.select(0, 0);
    auto result = makeTimingObject(runTimed(cfg.warmup, cfg.iterations, frame));
    int step = 0;
    result["moveCaret"] = makeTimingObject(runTimed(cfg.warmup, cfg.iterations, [&] {
        const auto at = (++step * 85u) % text.size();
        edit.select(at, at);
        frame();
    }));
    edit.select(text.size(), text.size());
    result["append"] = makeTimingObject(runTimed(cfg.warmup, cfg.iterations, [&] {
        edit.insert("x");
        frame();
    }));
    result["resize"] = makeTimingObject(runTimed(cfg.warmup, cfg.iterations, [&] {
        context.RenderFrame(root, list, 360.f + (++step % 3) * 10.f, 210);
    }));
    result["bytes"] = jsonInt(text.size());
    result["prims"] = jsonInt(list.prims().size());
    return result;
}

struct TreeCounters {
    std::uint64_t layouts{}, copies{}, hits{}, subtrees{}, allocations{}, measured{}, arranged{}, semantic{};

    explicit TreeCounters(const ui::UiContext& ctx)
        : layouts(ctx.layoutPasses), copies(ctx.retainedPrimBytesCopied),
          hits(ctx.retainedHits), subtrees(ctx.retainedSubtreeHits),
          measured(ctx.reusedMeasurements), arranged(ctx.reusedArrangements), semantic(ctx.semanticPasses) {}

    void render(ui::UiContext& ctx, ui::FlexBox& root, gfx::DrawList& list) {
        const auto before = benchAllocationCount();
        ctx.RenderFrame(root, list, 1280.f, 12000.f, 1.f);
        allocations += benchAllocationCount() - before;
    }

    void report(Json::Object& obj, const ui::UiContext& ctx) const {
        obj["layoutPasses"] = jsonInt(ctx.layoutPasses - layouts);
        obj["primBytesCopied"] = jsonInt(ctx.retainedPrimBytesCopied - copies);
        obj["retainedHits"] = jsonInt(ctx.retainedHits - hits);
        obj["subtreeHits"] = jsonInt(ctx.retainedSubtreeHits - subtrees);
        obj["allocations"] = jsonInt(allocations);
        obj["reusedMeasurements"] = jsonInt(ctx.reusedMeasurements - measured);
        obj["reusedArrangements"] = jsonInt(ctx.reusedArrangements - arranged);
        obj["semanticPasses"] = jsonInt(ctx.semanticPasses - semantic);
    }
};

void benchWidgetTree1k(Json::Object& benchmarks, const gfx::FontFace& font, const BenchConfig& cfg) {
    ui::UiContext context(font);
    ui::FlexBox root(ui::Direction::Column, 2.f, 4.f);
    root.semanticId = "tree/root";
    auto* mutableLabel = buildWidgetTree1k(root);
    gfx::DrawList list;
    for (int i = 0; i < cfg.warmup; ++i) {
        context.RenderFrame(root, list, 1280.f, 12000.f, 1.f);
    }
    const auto shapeBefore = context.shapeMisses;
    const auto ellipsizeBefore = context.ellipsizeMisses;
    const auto rasterBefore = context.glyphs.rasterizations;
    TreeCounters warm(context);
    const auto stats = runTimed(0, cfg.iterations, [&] { warm.render(context, root, list); });
    auto obj = makeTimingObject(stats);
    warm.report(obj, context);
    obj["prims"] = jsonInt(list.prims().size());
    obj["warmShapeMisses"] = jsonInt(context.shapeMisses - shapeBefore);
    obj["warmEllipsizeMisses"] = jsonInt(context.ellipsizeMisses - ellipsizeBefore);
    obj["warmRasterizations"] = jsonInt(context.glyphs.rasterizations - rasterBefore);

    int mutation = 0;
    TreeCounters changed(context);
    const auto mutatedStats = runTimed(0, cfg.iterations, [&] {
        mutableLabel->accessibleName = "Item 0 mutation " + std::to_string(++mutation);
        changed.render(context, root, list);
    });
    auto mutated = makeTimingObject(mutatedStats);
    changed.report(mutated, context);
    mutated["prims"] = jsonInt(list.prims().size());
    // Preserve timing keys for historical reports.
    obj["mutated_p50_us"] = mutatedStats.p50_us;
    obj["mutated_p95_us"] = mutatedStats.p95_us;
    benchmarks["widget_tree_1k_build"] = std::move(obj);
    benchmarks["widget_tree_1k_mutation"] = std::move(mutated);
}

ui::Button* buildCardGrid1080p(ui::FlexBox& root) {
    ui::Button* target = nullptr;
    for (int r = 0; r < 4; ++r) {
        auto& row = root.emplace<ui::FlexBox>(ui::Direction::Row, 12.f, 0.f);
        row.flexGrow = 1.f;
        for (int c = 0; c < 5; ++c) {
            const int idx = r * 5 + c;
            auto& btn = row.emplace<ui::Button>("Card " + std::to_string(idx));
            btn.semanticId = "grid/card/" + std::to_string(idx);
            btn.flexGrow = 1.f;
            if (r == 1 && c == 2) target = &btn;
        }
    }
    return target;
}

double computeDamagedAreaRatio(std::span<const gfx::RectF> rects, double totalArea) {
    double area = 0.0;
    for (const auto& r : rects) {
        area += static_cast<double>(r.width) * static_cast<double>(r.height);
    }
    return area / totalArea;
}

Json::Object benchSw1080pDamage(const gfx::FontFace& font, const BenchConfig& cfg) {
    ui::UiContext context(font);
    ui::FlexBox root(ui::Direction::Column, 12.f, 12.f);
    root.semanticId = "grid/root";
    auto* target = buildCardGrid1080p(root);
    gfx::DrawList baseFrame;
    gfx::DrawList hoverFrame;
    context.RenderFrame(root, baseFrame, 1920.f, 1080.f, 1.f);
    const auto tb = target->bounds;
    context.dispatch(root, window::PointerMoveEvent{tb.x + tb.width * 0.5f, tb.y + tb.height * 0.5f});
    context.RenderFrame(root, hoverFrame, 1920.f, 1080.f, 1.f);
    context.dispatch(root, window::PointerMoveEvent{-1e9f, -1e9f});
    context.RenderFrame(root, baseFrame, 1920.f, 1080.f, 1.f);

    const auto clear = ui::UiContext::rgba(context.theme.window);
    gfx::SoftwareBackend fullSw;
    fullSw.resize(1920, 1080);
    const auto fullStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        fullSw.render(hoverFrame, context.glyphs.atlas, context.sprites.atlas, clear);
    });

    gfx::SoftwareBackend incSw;
    incSw.resize(1920, 1080);
    incSw.renderIncremental(baseFrame, context.glyphs.atlas, context.sprites.atlas, clear);
    bool useHover = false;
    const auto incStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        useHover = !useHover;
        const auto& frame = useHover ? hoverFrame : baseFrame;
        incSw.renderIncremental(frame, context.glyphs.atlas, context.sprites.atlas, clear);
    });

    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 2u, 8u);
    ThreadPool pool(threads);
    gfx::SoftwareBackend mtFullSw;
    mtFullSw.resize(1920, 1080);
    mtFullSw.setThreadPool(&pool);
    const auto mtFullStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        mtFullSw.render(hoverFrame, context.glyphs.atlas, context.sprites.atlas, clear);
    });

    gfx::SoftwareBackend mtIncSw;
    mtIncSw.resize(1920, 1080);
    mtIncSw.setThreadPool(&pool);
    mtIncSw.renderIncremental(baseFrame, context.glyphs.atlas, context.sprites.atlas, clear);
    bool mtUseHover = false;
    const auto mtIncStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        mtUseHover = !mtUseHover;
        const auto& frame = mtUseHover ? hoverFrame : baseFrame;
        mtIncSw.renderIncremental(frame, context.glyphs.atlas, context.sprites.atlas, clear);
    });

    auto obj = makeTimingObject(incStats);
    obj["full_p50_us"] = fullStats.p50_us;
    obj["full_p95_us"] = fullStats.p95_us;
    obj["full_p99_us"] = fullStats.p99_us;
    obj["inc_p50_us"] = incStats.p50_us;
    obj["inc_p95_us"] = incStats.p95_us;
    obj["inc_p99_us"] = incStats.p99_us;
    obj["mt_threads"] = jsonInt(threads);
    obj["mt_full_p50_us"] = mtFullStats.p50_us;
    obj["mt_full_p95_us"] = mtFullStats.p95_us;
    obj["mt_inc_p50_us"] = mtIncStats.p50_us;
    obj["mt_inc_p95_us"] = mtIncStats.p95_us;
    obj["damagedRects"] = jsonInt(incSw.damagedRects().size());
    obj["damagedAreaRatio"] = computeDamagedAreaRatio(incSw.damagedRects(), 1920.0 * 1080.0);
    return obj;
}

void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
        return;
    }
    out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
}

void appendCodepointRange(std::vector<std::string>& lines, char32_t first, char32_t last) {
    std::string line;
    int count = 0;
    for (char32_t cp = first; cp <= last; ++cp) {
        appendUtf8(line, cp);
        if (++count == 32) {
            lines.push_back(std::move(line));
            line.clear();
            count = 0;
        }
    }
    if (!line.empty()) lines.push_back(std::move(line));
}

std::vector<gfx::ShapedRun> buildLatinCorpus(const gfx::FontFace& font) {
    std::vector<std::string> lines;
    appendCodepointRange(lines, 0x20, 0x7E);
    appendCodepointRange(lines, 0xA0, 0xFF);
    std::vector<gfx::ShapedRun> runs;
    runs.reserve(lines.size());
    for (const auto& line : lines) {
        runs.push_back(gfx::TextLayout::shape(line, font, 16.0, 1.0));
    }
    return runs;
}

void drawCorpus(ui::GlyphAtlasCache& cache, const std::vector<gfx::ShapedRun>& runs,
                gfx::DrawList& list, Color ink) {
    list.clear();
    gfx::Painter painter(list);
    float y = 24.f;
    for (const auto& run : runs) {
        cache.draw(painter, run, 8.f, y, 16.f, ink);
        y += 22.f;
    }
}

Json::Object benchGlyphRaster(const gfx::FontFace& font, const BenchConfig& cfg) {
    const auto runs = buildLatinCorpus(font);
    const Color ink = themeTokens().text;
    gfx::DrawList list;
    std::uint64_t coldRasterizations = 0;
    const auto coldStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        ui::GlyphAtlasCache coldCache(font);
        drawCorpus(coldCache, runs, list, ink);
        coldRasterizations = coldCache.rasterizations;
    });

    ui::GlyphAtlasCache warmCache(font);
    drawCorpus(warmCache, runs, list, ink);
    const auto warmBefore = warmCache.rasterizations;
    const auto warmStats = runTimed(0, cfg.iterations, [&] {
        drawCorpus(warmCache, runs, list, ink);
    });

    auto obj = makeTimingObject(warmStats);
    obj["cold_p50_us"] = coldStats.p50_us;
    obj["cold_p95_us"] = coldStats.p95_us;
    obj["cold_p99_us"] = coldStats.p99_us;
    obj["warm_p50_us"] = warmStats.p50_us;
    obj["warm_p95_us"] = warmStats.p95_us;
    obj["warm_p99_us"] = warmStats.p99_us;
    obj["coldRasterizations"] = jsonInt(coldRasterizations);
    obj["warmRasterizations"] = jsonInt(warmCache.rasterizations - warmBefore);
    return obj;
}

void build500Labels(ui::FlexBox& root) {
    int idx = 0;
    for (int r = 0; r < 25; ++r) {
        auto& row = root.emplace<ui::FlexBox>(ui::Direction::Row, 2.f, 0.f);
        row.flexShrink = 0.f;
        for (int c = 0; c < 20; ++c) {
            auto& lbl = row.emplace<ui::Label>("L" + std::to_string(idx), 12.f);
            lbl.semanticId = "lbl/" + std::to_string(idx);
            lbl.preferred = {48.f, 20.f};
            lbl.flexGrow = 1.f;
            lbl.flexShrink = 0.f;
            ++idx;
        }
    }
}

Json::Object benchAudit500Labels(const gfx::FontFace& font, const BenchConfig& cfg) {
    ui::UiContext context(font);
    ui::FlexBox root(ui::Direction::Column, 2.f, 4.f);
    root.semanticId = "audit/root";
    build500Labels(root);
    gfx::DrawList frame;
    context.RenderFrame(root, frame, 1024.f, 560.f, 1.f);

    std::size_t violations = 0;
    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        const auto report = agent::runAudits(root, context, frame);
        violations = report.violations.size();
    });

    auto obj = makeTimingObject(stats);
    obj["violations"] = jsonInt(violations);
    obj["labelCount"] = jsonInt(500);
    return obj;
}

std::vector<ui::VirtualList::Item> buildVirtualItems(std::size_t count) {
    std::vector<ui::VirtualList::Item> items;
    items.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto id = std::to_string(i);
        items.push_back({id, "Item " + id, "Row detail"});
    }
    return items;
}

Json::Object benchVirtualList100k(const gfx::FontFace& font, const BenchConfig& cfg) {
    constexpr std::size_t kItemCount = 100000;
    ui::UiContext context(font);
    ui::VirtualList list(buildVirtualItems(kItemCount));
    list.semanticId = "bench/vlist";
    gfx::DrawList drawList;
    context.RenderFrame(list, drawList, 800.f, 600.f, 1.f);

    const float maxOffset = list.maximum();
    constexpr std::array<float, 6> fractions{0.0f, 0.17f, 0.43f, 0.68f, 0.91f, 1.0f};
    std::size_t step = 0;
    std::size_t visibleItems = 0;
    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        const float offset = maxOffset * fractions[step++ % fractions.size()];
        list.scrollTo(offset);
        context.RenderFrame(list, drawList, 800.f, 600.f, 1.f);
        const auto range = list.visibleRange();
        visibleItems = range.second - range.first;
    });

    auto obj = makeTimingObject(stats);
    obj["itemCount"] = jsonInt(kItemCount);
    obj["visibleItems"] = jsonInt(visibleItems);
    return obj;
}

std::string benchTableCell(std::size_t row, std::size_t col) {
    if (col == 0) return std::to_string(row);
    return "R" + std::to_string(row) + "C" + std::to_string(col);
}

Json::Object benchTableView100k(const gfx::FontFace& font, const BenchConfig& cfg) {
    constexpr std::size_t kRowCount = 100000;
    ui::UiContext context(font);
    ui::TableView table;
    table.semanticId = "bench/table";
    table.setColumns({{"id", "ID", 90.f, 60.f, true, true},
                      {"alpha", "Alpha", 120.f, 70.f, true, true},
                      {"beta", "Beta", 120.f, 70.f, true, true},
                      {"gamma", "Gamma", 120.f, 70.f, true, true},
                      {"delta", "Delta", 120.f, 70.f, true, true}});
    table.setVirtualModel(kRowCount, [](std::size_t row, std::size_t col) {
        return benchTableCell(row, col);
    });
    gfx::DrawList drawList;
    context.RenderFrame(table, drawList, 800.f, 600.f, 1.f);

    const float maxOffset = table.maxScrollY();
    constexpr std::array<float, 6> fractions{0.0f, 0.19f, 0.37f, 0.58f, 0.83f, 1.0f};
    std::size_t step = 0;
    std::size_t visibleRows = 0;
    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        const float offset = maxOffset * fractions[step++ % fractions.size()];
        table.scrollTo(0.f, offset);
        context.RenderFrame(table, drawList, 800.f, 600.f, 1.f);
        const auto range = table.visibleRowRange();
        visibleRows = range.second - range.first;
    });

    auto obj = makeTimingObject(stats);
    obj["rowCount"] = jsonInt(kRowCount);
    obj["visibleRows"] = jsonInt(visibleRows);
    return obj;
}

std::pair<std::uint64_t, std::size_t> runEventLoopBurst() {
    HeadlessEventLoop loop;
    std::uint64_t callbacksRan = 0;
    for (int i = 0; i < 10000; ++i) {
        loop.post([&callbacksRan] { ++callbacksRan; });
    }
    for (int i = 0; i < 1000; ++i) {
        const int delayMs = (i * 37) % 100 + 1;
        loop.addTimer(delayMs, false, [&callbacksRan] { ++callbacksRan; });
    }
    loop.run();
    loop.advance(Clock::Time(100));
    loop.run();
    return {callbacksRan, loop.activeTimerCount()};
}

Json::Object benchEventLoop10k(const BenchConfig& cfg) {
    std::uint64_t callbacksRan = 0;
    std::size_t idleTimers = 0;
    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        const auto [ran, idle] = runEventLoopBurst();
        callbacksRan = ran;
        idleTimers = idle;
    });

    auto obj = makeTimingObject(stats);
    obj["callbacksRan"] = jsonInt(callbacksRan);
    obj["idleTimers"] = jsonInt(idleTimers);
    return obj;
}

void ensure(bool ok, std::string_view message);

std::uint64_t deltaPeakBytes(const BenchAllocStats& start, const BenchAllocStats& end) noexcept {
    const auto basePeak = start.liveBytes > 0
        ? static_cast<std::uint64_t>(start.liveBytes) : 0ULL;
    return end.peakLiveBytes > basePeak ? end.peakLiveBytes - basePeak : 0ULL;
}

TimingStats summarizeSamples(std::vector<double>& samples, std::int64_t iterations) {
    std::sort(samples.begin(), samples.end());
    return {percentileUs(samples, 0.50), percentileUs(samples, 0.95),
            percentileUs(samples, 0.99), iterations};
}

struct WorkloadMetrics {
    const ui::UiContext* ctx{};
    std::uint64_t layoutStart{};
    std::uint64_t semanticStart{};
    BenchAllocStats allocStart{};
    std::uint64_t layoutPasses{};
    std::uint64_t semanticPasses{};
    std::uint64_t allocations{};
    std::uint64_t bytesAllocated{};
    std::int64_t liveBytesDelta{};
    std::uint64_t peakLiveBytesDelta{};
    bool stopped{false};

    explicit WorkloadMetrics(const ui::UiContext* context = nullptr) noexcept : ctx(context) {
        reset();
    }
    ~WorkloadMetrics() noexcept {
        if (!stopped) stop();
    }
    WorkloadMetrics(const WorkloadMetrics&) = delete;
    WorkloadMetrics& operator=(const WorkloadMetrics&) = delete;

    void reset() noexcept {
        layoutStart = ctx ? ctx->layoutPasses : 0ULL;
        semanticStart = ctx ? ctx->semanticPasses : 0ULL;
        benchResetPeakLiveBytes();
        allocStart = benchAllocationStats();
        stopped = false;
    }

    void stop() noexcept {
        if (stopped) return;
        stopped = true;
        const auto allocEnd = benchAllocationStats();
        layoutPasses = ctx ? (ctx->layoutPasses - layoutStart) : 0ULL;
        semanticPasses = ctx ? (ctx->semanticPasses - semanticStart) : 0ULL;
        allocations = allocEnd.processCount - allocStart.processCount;
        bytesAllocated = allocEnd.processBytes - allocStart.processBytes;
        liveBytesDelta = allocEnd.liveBytes - allocStart.liveBytes;
        peakLiveBytesDelta = deltaPeakBytes(allocStart, allocEnd);
    }

    void writeTo(Json::Object& obj) const {
        obj["layoutPasses"] = jsonInt(layoutPasses);
        obj["semanticPasses"] = jsonInt(semanticPasses);
        obj["allocations"] = jsonInt(allocations);
        obj["bytesAllocated"] = jsonInt(bytesAllocated);
        obj["liveBytesDelta"] = Json(liveBytesDelta);
        obj["peakLiveBytesDelta"] = jsonInt(peakLiveBytesDelta);
    }
};

template <class Fn>
Json::Object measureWorkload(int warmup, int iterations, const ui::UiContext* ctx, Fn&& fn) {
    for (int i = 0; i < warmup; ++i) fn();
    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(iterations));
    WorkloadMetrics metrics(ctx);
    for (int i = 0; i < iterations; ++i) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        const auto finish = std::chrono::steady_clock::now();
        samples.push_back(std::chrono::duration<double, std::micro>(finish - start).count());
    }
    metrics.stop();
    auto obj = makeTimingObject(summarizeSamples(samples, static_cast<std::int64_t>(iterations)));
    metrics.writeTo(obj);
    return obj;
}

std::vector<ui::TableView::Column> makeTableModelColumns() {
    return {
        {"id", "ID", 90.f, 60.f, true, true},
        {"alpha", "Alpha", 120.f, 70.f, true, true},
        {"beta", "Beta", 120.f, 70.f, true, true},
        {"gamma", "Gamma", 120.f, 70.f, true, true},
        {"delta", "Delta", 120.f, 70.f, true, true},
    };
}

void populateItemModel(ui::ItemModel& model, std::size_t rowCount) {
    for (std::size_t i = 0; i < rowCount; ++i) {
        const std::string key = std::to_string(i);
        const auto mixed = (static_cast<std::uint64_t>(i) * 7919ULL) % rowCount;
        ui::ItemRow row;
        row.key = key;
        row.cells = {
            key,
            "B" + std::to_string(mixed),
            "G" + std::to_string(i % 97u),
            "D" + std::to_string(i % 31u),
            "E" + std::to_string(i % 13u),
        };
        model.insert(std::move(row));
    }
}

struct TableModelScene {
    ui::UiContext context;
    std::shared_ptr<ui::ItemModel> model;
    ui::TableView table;
    ui::VirtualList list;
    std::unique_ptr<ui::ItemBinding> tableBinding;
    std::unique_ptr<ui::ItemBinding> listBinding;
    gfx::DrawList tableDraw;
    gfx::DrawList listDraw;

    explicit TableModelScene(const gfx::FontFace& font)
        : context(font), model(std::make_shared<ui::ItemModel>()) {
        table.semanticId = "lw/table";
        list.semanticId = "lw/vlist";
    }

    void renderTable() { context.RenderFrame(table, tableDraw, 800.f, 600.f, 1.f); }
    void renderList() { context.RenderFrame(list, listDraw, 800.f, 600.f, 1.f); }
};

Json::Object benchTableBuild(TableModelScene& scene, std::size_t rowCount) {
    return measureWorkload(0, 1, &scene.context, [&] {
        populateItemModel(*scene.model, rowCount);
        scene.table.setColumns(makeTableModelColumns());
        scene.tableBinding = std::make_unique<ui::ItemBinding>(scene.model, scene.table);
        scene.listBinding = std::make_unique<ui::ItemBinding>(scene.model, scene.list);
        scene.renderTable();
        scene.renderList();
    });
}

Json::Object benchTableScroll(TableModelScene& scene, const BenchConfig& cfg) {
    constexpr std::array<float, 6> fractions{0.0f, 0.19f, 0.37f, 0.58f, 0.83f, 1.0f};
    const float maxOffset = scene.table.maxScrollY();
    std::size_t step = 0;
    std::size_t visibleRows = 0;
    auto obj = measureWorkload(cfg.smoke ? 1 : 2, cfg.smoke ? 2 : 12, &scene.context, [&] {
        scene.table.scrollTo(0.f, maxOffset * fractions[step++ % fractions.size()]);
        scene.renderTable();
        const auto range = scene.table.visibleRowRange();
        visibleRows = range.second - range.first;
    });
    obj["visibleRows"] = jsonInt(visibleRows);
    return obj;
}

Json::Object benchTableSort(TableModelScene& scene, const BenchConfig& cfg) {
    bool asc = false;
    auto obj = measureWorkload(0, cfg.smoke ? 1 : 3, &scene.context, [&] {
        asc = !asc;
        scene.table.setSort(1, asc ? ui::SortOrder::Ascending : ui::SortOrder::Descending);
        scene.renderTable();
    });
    scene.table.setSort(1, ui::SortOrder::None);
    scene.renderTable();
    return obj;
}

Json::Object benchTableFilter(TableModelScene& scene, const BenchConfig& cfg) {
    const auto filterTenPct = [](const ui::ItemRow& row) {
        return !row.key.empty() && row.key.back() == '0';
    };
    std::size_t filteredRows = 0;
    auto obj = measureWorkload(0, cfg.smoke ? 1 : 5, &scene.context, [&] {
        scene.tableBinding->setFilter(filterTenPct);
        scene.renderTable();
        filteredRows = scene.tableBinding->keys().size();
        scene.tableBinding->setFilter({});
        scene.renderTable();
    });
    obj["filteredRows"] = jsonInt(filteredRows);
    return obj;
}

Json::Object benchTableMutate(TableModelScene& scene, const BenchConfig& cfg) {
    std::size_t seq = 0;
    return measureWorkload(0, cfg.smoke ? 2 : 10, &scene.context, [&] {
        const std::string key = "ins/" + std::to_string(++seq);
        const std::size_t mid = scene.model->keys().size() / 2;
        scene.model->insert({key, {key, "Mid", "G0", "D0", "E0"}, {}}, mid);
        scene.model->update(key, {key, "Upd", "G1", "D1", "E1"});
        scene.model->erase(key);
        scene.renderTable();
    });
}

ui::ItemModel::Page makeLoadedPage(const ui::ItemModel::Keys& keys, std::size_t seq) {
    ui::ItemModel::Page page;
    page.reserve(keys.size());
    const std::string tag = "P" + std::to_string(seq);
    for (const auto& key : keys) page.push_back({key, tag, "G2", "D2", "E2"});
    return page;
}

Json::Object benchTableDelayedPage(TableModelScene& scene, const BenchConfig& cfg) {
    ThreadPool pool(1);
    HeadlessEventLoop loop;
    std::size_t step = 0;
    bool loadFailed = false;
    const auto failed = [&loadFailed](std::exception_ptr) { loadFailed = true; };
    return measureWorkload(0, cfg.smoke ? 2 : 10, &scene.context, [&] {
        const std::size_t total = scene.model->keys().size();
        const std::size_t count = std::min<std::size_t>(128, total);
        const std::size_t span = total > count ? total - count : 1;
        const std::size_t seq = ++step;
        const std::size_t first = (seq * 128u) % span;
        auto loader = [seq](TaskStopToken, const ui::ItemModel::Keys& keys) {
            return makeLoadedPage(keys, seq);
        };
        auto handle = scene.model->load(first, count, pool, loop, std::move(loader), failed);
        ensure(handle.posted.get(), "delayedPage128 completion was not queued");
        loop.run();
        ensure(!loadFailed, "delayedPage128 loader failed");
        scene.renderTable();
    });
}

void clickTableRow(TableModelScene& scene, std::size_t row, std::uint8_t mods) {
    scene.table.revealRow(row);
    scene.renderTable();
    const auto rb = scene.table.rowBounds(row);
    window::PointerButtonEvent click;
    click.x = rb.x + 20.f;
    click.y = rb.y + rb.height * 0.5f;
    click.button = window::MouseButton::Left;
    click.pressed = true;
    click.mods = mods;
    scene.table.onPointer(click, scene.context);
    click.pressed = false;
    scene.table.onPointer(click, scene.context);
}

Json::Object benchTableShiftSpan(TableModelScene& scene, const BenchConfig& cfg) {
    const std::size_t span = cfg.smoke ? 200u : 5000u;
    const std::size_t baseRow = 10u;
    const std::size_t targetRow = baseRow + span - 1u;
    const std::size_t midRow = baseRow + span / 2u;
    scene.table.setSelectionMode(ui::SelectionMode::Extended);
    std::size_t selectedCount = 0;
    auto obj = measureWorkload(0, cfg.smoke ? 2 : 5, &scene.context, [&] {
        scene.table.clearSelection();
        scene.table.selectRow(baseRow);
        clickTableRow(scene, targetRow, window::ModShift);
        clickTableRow(scene, midRow, window::ModCtrl);
        selectedCount = scene.table.selectionModel().effectiveSelectedCount();
    });
    scene.table.clearSelection();
    scene.table.setSelectionMode(ui::SelectionMode::Single);
    obj["selectedCount"] = jsonInt(selectedCount);
    return obj;
}

Json::Object benchTableAnchorStability(TableModelScene& scene) {
    scene.table.scrollTo(0.f, scene.table.maxScrollY() * 0.5f);
    scene.renderTable();
    const auto firstBefore = scene.table.visibleRowRange().first;
    const auto keysBefore = scene.tableBinding->keys();
    const std::string anchorKey = keysBefore.at(firstBefore);
    const std::string oldTopKey = keysBefore.at(0);
    const double rowH = static_cast<double>(scene.table.rowHeight());
    const double insetBefore = static_cast<double>(scene.table.scrollY()) - static_cast<double>(firstBefore) * rowH;

    auto obj = measureWorkload(0, 1, &scene.context, [&] {
        scene.model->insert({"anchor/above", {"anchor/above", "New", "G0", "D0", "E0"}, {}}, 0);
        scene.model->erase(oldTopKey);
        scene.table.setSort(1, ui::SortOrder::Ascending);
        scene.renderTable();
        scene.table.setSort(1, ui::SortOrder::None);
        scene.renderTable();
        scene.tableBinding->setFilter([&anchorKey](const ui::ItemRow& row) {
            return row.key == anchorKey || (!row.key.empty() && (row.key.back() & 1) == 0);
        });
        scene.renderTable();
        scene.tableBinding->setFilter({});
        scene.renderTable();
    });

    const auto afterFirst = scene.table.visibleRowRange().first;
    const auto& keysAfter = scene.tableBinding->keys();
    const bool matched = afterFirst < keysAfter.size() && keysAfter[afterFirst] == anchorKey;
    const auto anchorIdx = scene.model->indexOf(anchorKey);
    const double expectedY = static_cast<double>(anchorIdx) * rowH + insetBefore;
    const double drift = anchorIdx != std::string::npos
        ? std::abs(static_cast<double>(scene.table.scrollY()) - expectedY) : 0.0;
    ensure(std::isfinite(drift) && drift >= 0.0, "invalid anchorDriftPx");
    obj["anchorTopKeyMatched"] = jsonInt(matched ? 1 : 0);
    obj["anchorDriftPx"] = drift;
    return obj;
}

Json::Object benchTableModel100k(const gfx::FontFace& font, const BenchConfig& cfg) {
    const std::size_t rowCount = cfg.smoke ? 2000u : 100000u;
    TableModelScene scene(font);
    return {
        {"rowCount", jsonInt(rowCount)},
        {"build", benchTableBuild(scene, rowCount)},
        {"scroll", benchTableScroll(scene, cfg)},
        {"sort", benchTableSort(scene, cfg)},
        {"filter", benchTableFilter(scene, cfg)},
        {"mutate", benchTableMutate(scene, cfg)},
        {"delayedPage128", benchTableDelayedPage(scene, cfg)},
        {"shiftSpan5k", benchTableShiftSpan(scene, cfg)},
        {"anchorStability", benchTableAnchorStability(scene)},
    };
}

struct BenchSpellChecker final : richtext::SpellChecker {
    std::vector<richtext::SpellRange> checkBlock(std::string_view text) override {
        const auto pos = text.find("mispeld");
        if (pos == std::string_view::npos) return {};
        return {{pos, 7}};
    }
    std::vector<std::string> suggestions(std::string_view) override { return {"misspelled"}; }
    void addWord(std::string_view) override {}
};

gfx::Image makeSolidDocImage(unsigned w, unsigned h, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    gfx::Image img{w, h, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4u, 255)};
    for (std::size_t i = 0; i < img.pixels.size(); i += 4u) {
        img.pixels[i] = r;
        img.pixels[i + 1] = g;
        img.pixels[i + 2] = b;
    }
    return img;
}

richtext::Block makeBenchRichTable(std::size_t id) {
    richtext::Block table;
    table.kind = richtext::BlockKind::Table;
    table.table.rows.resize(4);
    for (std::size_t r = 0; r < 4; ++r) {
        table.table.rows[r].cells.resize(3);
        for (std::size_t c = 0; c < 3; ++c) {
            richtext::Block cell;
            cell.text = "T" + std::to_string(id) + "R" + std::to_string(r) + "C" + std::to_string(c);
            table.table.rows[r].cells[c].blocks.push_back(std::move(cell));
        }
    }
    return table;
}

std::string buildRichParagraphBody(std::size_t idx, bool withLink, bool withMisspell, bool withImage) {
    static constexpr std::string_view kSentence =
        "Nuski renders structured documents with predictable layout, crisp typography, "
        "and smooth scrolling across desktop views. ";
    std::string text;
    text.reserve(920);
    if (withImage) text.append("\xef\xbf\xbc ");
    else if (withLink) text.append("ReadMore ");
    for (int r = 0; r < 7; ++r) text.append(kSentence);
    text.append("Block ");
    text.append(std::to_string(idx));
    if (withMisspell) text.append(" mispeld");
    return text;
}

void applyRichSpan(richtext::Block& b, std::size_t i, std::size_t imgSlot0,
                   bool isImage, bool withLink) {
    if (isImage) {
        richtext::InlineSpan span;
        span.start = 0;
        span.length = 3;
        span.isImage = true;
        span.imageKey = (i == imgSlot0) ? "img/0" : "img/1";
        span.altText = "Figure";
        span.imgWidth = (i == imgSlot0) ? 64.f : 48.f;
        span.imgHeight = 48.f;
        b.spans.push_back(std::move(span));
        return;
    }
    if (!withLink) return;
    richtext::InlineSpan span;
    span.start = 0;
    span.length = 8;
    span.style.href = "https://example.invalid/doc/" + std::to_string(i);
    b.spans.push_back(std::move(span));
}

richtext::Block makeRichTextBlock(std::size_t i, std::size_t imgSlot0, std::size_t imgSlot1) {
    const bool isImage = (i == imgSlot0 || i == imgSlot1);
    const bool withLink = !isImage && (i % 4u == 0u);
    richtext::Block b;
    if (!isImage && (i % 10u == 0u)) {
        b.kind = richtext::BlockKind::Heading;
        b.style.headingLevel = static_cast<int>((i % 3u) + 1u);
    } else if (!isImage && (i % 5u == 0u)) {
        b.kind = richtext::BlockKind::ListItem;
        b.style.listMarker = richtext::ListMarker::Disc;
    }
    b.text = buildRichParagraphBody(i, withLink, (i % 4u == 0u), isImage);
    applyRichSpan(b, i, imgSlot0, isImage, withLink);
    return b;
}

richtext::RichDocument buildRichDoc(std::size_t blockCount) {
    richtext::RichDocument doc;
    doc.generation = 1;
    doc.blocks.reserve(blockCount);
    const std::size_t t0 = blockCount / 4u;
    const std::size_t t1 = blockCount / 2u;
    const std::size_t t2 = (blockCount * 3u) / 4u;
    const std::size_t img0 = blockCount / 5u;
    const std::size_t img1 = (blockCount * 4u) / 5u;
    for (std::size_t i = 0; i < blockCount; ++i) {
        if (i == t0 || i == t1 || i == t2) doc.blocks.push_back(makeBenchRichTable(i));
        else doc.blocks.push_back(makeRichTextBlock(i, img0, img1));
    }
    return doc;
}

std::vector<std::size_t> collectPlainParagraphIndices(const richtext::RichDocument& doc) {
    std::vector<std::size_t> indices;
    const auto textBlocks = doc.textBlocks();
    for (std::size_t i = 0; i < textBlocks.size(); ++i) {
        const auto* block = textBlocks[i].block;
        if (block && block->kind == richtext::BlockKind::Paragraph && block->spans.empty())
            indices.push_back(i);
    }
    return indices;
}

Json::Object benchRichUndoBurst(richtext::RichTextEditor& editor, ui::UiContext& ctx,
                                gfx::DrawList& list, std::size_t editBlock, const BenchConfig& cfg) {
    const int burst = cfg.smoke ? 16 : 64;
    editor.setCaret({editBlock, 0});
    ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    WorkloadMetrics metrics(&ctx);
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < burst; ++i) {
        ensure(editor.pastePlain("x"), "undoBurst pastePlain failed");
    }
    const auto finish = std::chrono::steady_clock::now();
    metrics.stop();
    const double elapsedUs = std::chrono::duration<double, std::micro>(finish - start).count();
    int undoSteps = 0;
    while (undoSteps < burst && editor.undo()) ++undoSteps;
    auto obj = makeTimingObject({elapsedUs, elapsedUs, elapsedUs, 1});
    metrics.writeTo(obj);
    obj["undoLiveBytesDelta"] = Json(metrics.liveBytesDelta);
    obj["undoPeakBytesDelta"] = jsonInt(metrics.peakLiveBytesDelta);
    obj["undoSteps"] = jsonInt(static_cast<std::uint64_t>(undoSteps));
    return obj;
}

Json::Object benchRichResizeZoom(richtext::RichTextEditor& editor, ui::UiContext& ctx,
                                 gfx::DrawList& list, std::size_t editBlock, const BenchConfig& cfg) {
    editor.setCaret({editBlock, 0});
    ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    const double beforeY = static_cast<double>(editor.scrollOffset().y);
    int step = 0;
    auto obj = measureWorkload(0, cfg.smoke ? 2 : 6, &ctx, [&] {
        const bool zoomed = (++step & 1) != 0;
        ctx.RenderFrame(editor, list, zoomed ? 620.f : 800.f, 600.f, zoomed ? 1.25f : 1.f);
    });
    const double afterY = static_cast<double>(editor.scrollOffset().y);
    ensure(std::isfinite(beforeY) && beforeY >= 0.0, "invalid scrollOffsetYBefore");
    ensure(std::isfinite(afterY) && afterY >= 0.0, "invalid scrollOffsetYAfter");
    obj["scrollOffsetYBefore"] = beforeY;
    obj["scrollOffsetYAfter"] = afterY;
    return obj;
}

std::pair<Json::Object, Json::Object> benchRichTypingAndBackspace(
    richtext::RichTextEditor& editor, ui::UiContext& ctx, gfx::DrawList& list,
    std::size_t editBlock, const BenchConfig& cfg) {
    const int warm = cfg.smoke ? 0 : 1;
    const int iters = cfg.smoke ? 2 : 10;
    editor.setCaret({editBlock, 0});
    auto typing = measureWorkload(warm, iters, &ctx, [&] {
        editor.onText(window::TextInputEvent{"a"}, ctx);
        ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    });
    editor.setCaret({editBlock, 0});
    editor.onText(window::TextInputEvent{std::string(static_cast<std::size_t>(warm + iters + 4), 'a')}, ctx);
    auto backspace = measureWorkload(warm, iters, &ctx, [&] {
        window::KeyEvent ev;
        ev.key = window::Key::Backspace;
        ev.pressed = true;
        editor.onKey(ev, ctx);
        ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    });
    return {std::move(typing), std::move(backspace)};
}

std::pair<Json::Object, Json::Object> benchRichCaretAndIme(
    richtext::RichTextEditor& editor, ui::UiContext& ctx, gfx::DrawList& list,
    const std::vector<std::size_t>& plainBlocks, std::size_t editBlock, const BenchConfig& cfg) {
    const int warm = cfg.smoke ? 0 : 1;
    const int caretIters = cfg.smoke ? 2 : 15;
    const int imeIters = cfg.smoke ? 2 : 10;
    editor.setCaret({plainBlocks.front(), 0});
    ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    const std::size_t caretTargets = std::min<std::size_t>(8, plainBlocks.size());
    std::size_t caretStep = 0;
    auto caretMove = measureWorkload(warm, caretIters, &ctx, [&] {
        editor.setCaret({plainBlocks[caretStep++ % caretTargets], 0});
        ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    });
    editor.setCaret({editBlock, 0});
    ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    auto imePreedit = measureWorkload(warm, imeIters, &ctx, [&] {
        window::ImePreeditEvent pe;
        pe.text = "pre";
        pe.cursorStart = 0;
        pe.cursorEnd = 3;
        editor.onPreedit(pe, ctx);
        ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
        editor.onPreedit(window::ImePreeditEvent{}, ctx);
        ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    });
    return {std::move(caretMove), std::move(imePreedit)};
}

Json::Object benchRichEditor400Blocks(const gfx::FontFace& font, const BenchConfig& cfg) {
    const std::size_t blockCount = cfg.smoke ? 40u : 400u;
    const auto doc = buildRichDoc(blockCount);
    const std::size_t docBytes = doc.plainText().size();
    const auto plainBlocks = collectPlainParagraphIndices(doc);
    ensure(!plainBlocks.empty(), "rich_editor_400_blocks has no plain paragraphs");
    const std::size_t editBlock = plainBlocks[plainBlocks.size() / 2u];

    gfx::DocumentImageCache images;
    ensure(images.insert(1, "img/0", makeSolidDocImage(64, 48, 60, 120, 200)), "img/0 insert failed");
    ensure(images.insert(1, "img/1", makeSolidDocImage(48, 48, 200, 90, 70)), "img/1 insert failed");
    BenchSpellChecker checker;
    ui::UiContext ctx(font);
    gfx::DrawList list;

    auto initialLayout = measureWorkload(0, cfg.smoke ? 1 : 3, &ctx, [&] {
        richtext::RichTextEditor cold(doc, &images);
        cold.setSpellChecker(&checker);
        ctx.RenderFrame(cold, list, 800.f, 600.f, 1.f);
    });

    richtext::RichTextEditor editor(doc, &images);
    editor.setSpellChecker(&checker);
    ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    ctx.focus(&editor);

    auto repaint = measureWorkload(cfg.smoke ? 1 : 2, cfg.smoke ? 2 : 10, &ctx, [&] {
        ctx.RenderFrame(editor, list, 800.f, 600.f, 1.f);
    });
    auto [typing, backspace] = benchRichTypingAndBackspace(editor, ctx, list, editBlock, cfg);
    auto [caretMove, imePreedit] = benchRichCaretAndIme(editor, ctx, list, plainBlocks, editBlock, cfg);
    auto undoBurst = benchRichUndoBurst(editor, ctx, list, editBlock, cfg);
    auto resizeZoom = benchRichResizeZoom(editor, ctx, list, editBlock, cfg);

    return {
        {"blockCount", jsonInt(blockCount)},
        {"bytes", jsonInt(docBytes)},
        {"initialLayout", std::move(initialLayout)},
        {"repaint", std::move(repaint)},
        {"typing", std::move(typing)},
        {"backspace", std::move(backspace)},
        {"caretMove", std::move(caretMove)},
        {"imePreedit", std::move(imePreedit)},
        {"undoBurst", std::move(undoBurst)},
        {"resizeZoom", std::move(resizeZoom)},
    };
}

std::string buildPlainEditorText(std::size_t lineCount) {
    static constexpr std::string_view kPrefix =
        "The quick brown fox jumps over the lazy dog. A second sentence fits cleanly on line ";
    std::string text;
    text.reserve(lineCount * 90u);
    for (std::size_t i = 0; i < lineCount; ++i) {
        text.append(kPrefix);
        std::string num = std::to_string(i % 10000u);
        while (num.size() < 4u) num.insert(num.begin(), '0');
        text.append(num);
        text.append(".\n");
    }
    return text;
}

Json::Object benchPlainEditor4kLines(const gfx::FontFace& font, const BenchConfig& cfg) {
    const std::size_t lineCount = cfg.smoke ? 400u : 4000u;
    const std::string text = buildPlainEditorText(lineCount);
    ui::UiContext ctx(font);
    ui::OverlayStack root;
    gfx::DrawList list;
    auto& edit = root.emplace<ui::TextEdit>(text);
    edit.wordWrap = true;
    auto frame = [&] { ctx.RenderFrame(root, list, 360.f, 210.f, 1.f); };
    frame();
    ctx.focus(&edit);
    edit.select(0, 0);

    const int opsIters = cfg.smoke ? 2 : 10;
    const int warmup = cfg.smoke ? 0 : 1;
    auto repaint = measureWorkload(warmup, opsIters, &ctx, frame);
    std::size_t step = 0;
    auto moveCaret = measureWorkload(warmup, opsIters, &ctx, [&] {
        const auto sz = std::max<std::size_t>(1, edit.text().size());
        const auto at = (++step * 181u) % sz;
        edit.select(at, at);
        frame();
    });
    auto append = measureWorkload(warmup, opsIters, &ctx, [&] {
        const auto end = edit.text().size();
        edit.select(end, end);
        edit.insert("x");
        frame();
    });
    auto midInsert = measureWorkload(warmup, opsIters, &ctx, [&] {
        const auto mid = edit.text().size() / 2u;
        edit.select(mid, mid);
        edit.insert("y");
        frame();
    });
    auto multiEdit = measureWorkload(warmup, opsIters, &ctx, [&] {
        const auto base = edit.text().size() / 3u;
        edit.select(base, base);
        edit.insert("a");
        edit.select(std::min(base + 120u, edit.text().size()), std::min(base + 120u, edit.text().size()));
        edit.insert("b");
        edit.select(std::min(base + 240u, edit.text().size()), std::min(base + 240u, edit.text().size()));
        edit.insert("c");
        frame();
    });
    auto resize = measureWorkload(warmup, cfg.smoke ? 2 : 5, &ctx, [&] {
        ctx.RenderFrame(root, list, 360.f + static_cast<float>((++step % 3u) * 20u), 210.f, 1.f);
    });

    return {
        {"lineCount", jsonInt(lineCount)},
        {"bytes", jsonInt(text.size())},
        {"repaint", std::move(repaint)},
        {"moveCaret", std::move(moveCaret)},
        {"append", std::move(append)},
        {"midInsert", std::move(midInsert)},
        {"multiEdit", std::move(multiEdit)},
        {"resize", std::move(resize)},
    };
}

ui::Label* buildMultiWindowTree(ui::FlexBox& root, std::size_t windowIdx) {
    ui::Label* first = nullptr;
    const std::string prefix = "mw/" + std::to_string(windowIdx) + "/";
    for (int i = 0; i < 20; ++i) {
        auto& row = root.emplace<ui::FlexBox>(ui::Direction::Row, 6.f, 0.f);
        row.flexShrink = 0.f;
        auto& lbl = row.emplace<ui::Label>("W" + std::to_string(windowIdx) + " Row " + std::to_string(i));
        lbl.semanticId = prefix + "lbl/" + std::to_string(i);
        if (!first) first = &lbl;
        auto& btn = row.emplace<ui::Button>("Open " + std::to_string(i));
        btn.semanticId = prefix + "btn/" + std::to_string(i);
    }
    return first;
}

struct MultiWindowAccum {
    std::vector<double> samples;
    std::uint64_t retainedHits{};
    std::uint64_t layoutPasses{};
    std::uint64_t semanticPasses{};
    std::uint64_t allocations{};
    std::uint64_t bytesAllocated{};
    std::int64_t cumulativeLive{0};
    std::int64_t liveBytesDelta{0};
    std::uint64_t peakLiveBytesDelta{0};

    void recordAlloc(const BenchAllocStats& start, const BenchAllocStats& end) noexcept {
        allocations += end.processCount - start.processCount;
        bytesAllocated += end.processBytes - start.processBytes;
        const auto stepPeak = cumulativeLive + static_cast<std::int64_t>(deltaPeakBytes(start, end));
        const auto clampedPeak = static_cast<std::uint64_t>(std::max<std::int64_t>(0, stepPeak));
        peakLiveBytesDelta = std::max(peakLiveBytesDelta, clampedPeak);
        cumulativeLive += end.liveBytes - start.liveBytes;
        liveBytesDelta = cumulativeLive;
    }

    Json::Object toJson(std::int64_t iterations) {
        auto obj = makeTimingObject(summarizeSamples(samples, iterations));
        obj["layoutPasses"] = jsonInt(layoutPasses);
        obj["semanticPasses"] = jsonInt(semanticPasses);
        obj["allocations"] = jsonInt(allocations);
        obj["bytesAllocated"] = jsonInt(bytesAllocated);
        obj["liveBytesDelta"] = Json(liveBytesDelta);
        obj["peakLiveBytesDelta"] = jsonInt(peakLiveBytesDelta);
        return obj;
    }
};

struct MultiWindowRig {
    static constexpr std::array<float, 4> kScales{1.0f, 1.5f, 1.0f, 1.5f};
    std::shared_ptr<ui::TextResources> shared;
    std::array<std::unique_ptr<ui::UiContext>, 4> contexts;
    std::array<std::unique_ptr<ui::FlexBox>, 4> roots;
    std::array<ui::Label*, 4> labels{};
    std::array<gfx::DrawList, 4> lists;

    explicit MultiWindowRig(const gfx::FontFace& font)
        : shared(std::make_shared<ui::TextResources>(font)) {
        for (std::size_t w = 0; w < 4; ++w) {
            contexts[w] = std::make_unique<ui::UiContext>(shared);
            roots[w] = std::make_unique<ui::FlexBox>(ui::Direction::Column, 4.f, 8.f);
            roots[w]->semanticId = "mw/" + std::to_string(w) + "/root";
            labels[w] = buildMultiWindowTree(*roots[w], w);
        }
    }

    void render(std::size_t w) {
        contexts[w]->RenderFrame(*roots[w], lists[w], 640.f, 480.f, kScales[w]);
    }
};

void stepMultiWindowMeasured(MultiWindowRig& rig, std::size_t step,
                             MultiWindowAccum& mutating, MultiWindowAccum& idle) {
    const auto w0L = rig.contexts[0]->layoutPasses;
    const auto w0S = rig.contexts[0]->semanticPasses;
    benchResetPeakLiveBytes();
    const auto w0A0 = benchAllocationStats();
    const auto w0T0 = std::chrono::steady_clock::now();
    rig.labels[0]->accessibleName = "Win0 tick " + std::to_string(step);
    rig.labels[0]->fontSize = 12.f + static_cast<float>(step % 25u) * 0.5f;
    rig.render(0);
    const auto w0T1 = std::chrono::steady_clock::now();
    const auto w0A1 = benchAllocationStats();
    mutating.samples.push_back(std::chrono::duration<double, std::micro>(w0T1 - w0T0).count());
    mutating.layoutPasses += rig.contexts[0]->layoutPasses - w0L;
    mutating.semanticPasses += rig.contexts[0]->semanticPasses - w0S;
    mutating.recordAlloc(w0A0, w0A1);

    std::uint64_t r0 = 0, l0 = 0, s0 = 0;
    for (std::size_t w = 1; w < 4; ++w) {
        r0 += rig.contexts[w]->retainedHits;
        l0 += rig.contexts[w]->layoutPasses;
        s0 += rig.contexts[w]->semanticPasses;
    }
    benchResetPeakLiveBytes();
    const auto iA0 = benchAllocationStats();
    const auto iT0 = std::chrono::steady_clock::now();
    for (std::size_t w = 1; w < 4; ++w) rig.render(w);
    const auto iT1 = std::chrono::steady_clock::now();
    const auto iA1 = benchAllocationStats();
    std::uint64_t r1 = 0, l1 = 0, s1 = 0;
    for (std::size_t w = 1; w < 4; ++w) {
        r1 += rig.contexts[w]->retainedHits;
        l1 += rig.contexts[w]->layoutPasses;
        s1 += rig.contexts[w]->semanticPasses;
    }
    idle.samples.push_back(std::chrono::duration<double, std::micro>(iT1 - iT0).count());
    idle.retainedHits += r1 - r0;
    idle.layoutPasses += l1 - l0;
    idle.semanticPasses += s1 - s0;
    idle.recordAlloc(iA0, iA1);
}

void writeSpritePattern(gfx::SkylineAtlas& atlas, gfx::AtlasRegion reg, std::uint8_t seed) {
    std::vector<std::uint8_t> pixels(16u * 16u * 4u, 255);
    for (std::size_t i = 0; i < pixels.size(); i += 4u) {
        pixels[i] = seed;
        pixels[i + 1] = static_cast<std::uint8_t>(seed + 37u);
        pixels[i + 2] = static_cast<std::uint8_t>(seed + 91u);
    }
    ensure(atlas.write(reg, pixels), "atlasUploadSimulation write failed");
}

void uploadTracked(gpu::detail::AtlasUploadTracker& tracker, const gfx::DrawList& list,
                   gfx::SkylineAtlas& masks, gfx::SkylineAtlas& sprites, bool fresh,
                   std::uint64_t* uploadBytes = nullptr) {
    gpu::detail::Frame frame(list, masks, sprites);
    const auto rect = tracker.dirtyForPage(frame.sprites, 0, fresh);
    if (uploadBytes) {
        *uploadBytes += static_cast<std::uint64_t>(rect.width) *
                        static_cast<std::uint64_t>(rect.height) * 4ULL;
    }
    frame.uploaded();
    tracker.markUploaded(frame.sprites);
}

Json::Object benchAtlasUploadSimulation(const BenchConfig& cfg) {
    gfx::SkylineAtlas masks{gfx::AtlasFormat::R8, 1};
    gfx::SkylineAtlas sprites{gfx::AtlasFormat::RGBA8, 1};
    const auto regA = sprites.allocate(16, 16);
    const auto regB = sprites.allocate(16, 16);
    ensure(regA.has_value() && regB.has_value(), "atlasUploadSimulation allocate failed");
    writeSpritePattern(sprites, *regA, 1);
    writeSpritePattern(sprites, *regB, 2);
    gfx::DrawList list;
    gfx::Painter painter(list);
    painter.drawSprite({16.f, 16.f, 16.f, 16.f}, *regA, {255, 255, 255, 255}, 0);
    painter.drawSprite({64.f, 16.f, 16.f, 16.f}, *regB, {255, 255, 255, 255}, 0);

    gpu::detail::AtlasUploadTracker trackerA, trackerB;
    uploadTracked(trackerA, list, masks, sprites, true);
    uploadTracked(trackerB, list, masks, sprites, true);

    std::uint8_t seed = 3;
    std::uint64_t trackerBUploadBytes = 0;
    const int iters = cfg.smoke ? 2 : 25;
    auto obj = measureWorkload(0, iters, nullptr, [&] {
        writeSpritePattern(sprites, *regA, seed++);
        uploadTracked(trackerA, list, masks, sprites, false);
        writeSpritePattern(sprites, *regB, seed++);
        uploadTracked(trackerB, list, masks, sprites, false, &trackerBUploadBytes);
    });
    obj["trackerBUploadBytes"] = jsonInt(trackerBUploadBytes);
    return obj;
}

Json::Object benchMultiWindow4SharedText(const gfx::FontFace& font, const BenchConfig& cfg) {
    MultiWindowRig rig(font);
    for (int i = 0; i < cfg.warmup; ++i) {
        for (std::size_t w = 0; w < 4; ++w) rig.render(w);
    }
    const int iters = cfg.smoke ? 2 : 25;
    const auto rasterBefore = rig.shared->glyphs.rasterizations;
    MultiWindowAccum mutating, idle;
    mutating.samples.reserve(static_cast<std::size_t>(iters));
    idle.samples.reserve(static_cast<std::size_t>(iters));
    for (int i = 0; i < iters; ++i) {
        stepMultiWindowMeasured(rig, static_cast<std::size_t>(i + 1), mutating, idle);
    }
    auto mutObj = mutating.toJson(iters);
    mutObj["glyphRasterizations"] = jsonInt(rig.shared->glyphs.rasterizations - rasterBefore);
    auto idleObj = idle.toJson(iters);
    idleObj["retainedHits"] = jsonInt(idle.retainedHits);
    return {
        {"mutatingWindow", std::move(mutObj)},
        {"idleSiblings", std::move(idleObj)},
        {"atlasUploadSimulation", benchAtlasUploadSimulation(cfg)},
    };
}

Json::Object benchLargeWorkloads(const gfx::FontFace& font, const BenchConfig& cfg) {
    return {
        {"table_model_100k", benchTableModel100k(font, cfg)},
        {"rich_editor_400_blocks", benchRichEditor400Blocks(font, cfg)},
        {"plain_editor_4k_lines", benchPlainEditor4kLines(font, cfg)},
        {"multi_window_4_shared_text", benchMultiWindow4SharedText(font, cfg)},
    };
}

struct Present1080pScene {
    ui::UiContext context;
    ui::FlexBox root;
    gfx::DrawList baseFrame;
    gfx::DrawList hoverFrame;
    gfx::Rgba8 clear{};

    explicit Present1080pScene(const gfx::FontFace& font)
        : context(font), root(ui::Direction::Column, 12.f, 12.f) {
        root.semanticId = "present/root";
        auto* target = buildCardGrid1080p(root);
        context.RenderFrame(root, baseFrame, 1920.f, 1080.f, 1.f);
        const auto tb = target->bounds;
        context.dispatch(root, window::PointerMoveEvent{tb.x + tb.width * 0.5f,
                                                        tb.y + tb.height * 0.5f});
        context.RenderFrame(root, hoverFrame, 1920.f, 1080.f, 1.f);
        context.dispatch(root, window::PointerMoveEvent{-1e9f, -1e9f});
        context.RenderFrame(root, baseFrame, 1920.f, 1080.f, 1.f);
        clear = ui::UiContext::rgba(context.theme.window);
    }
};

window::NativeSurfaceHandle makeHeadless1080pHandle() {
    window::NativeSurfaceHandle handle;
    handle.kind = window::SurfaceKind::Headless;
    handle.widthPx = 1920;
    handle.heightPx = 1080;
    handle.scale = 1.f;
    return handle;
}

TimingStats benchPresenterIncremental(window::SoftwarePresenter& presenter,
                                      Present1080pScene& scene, const BenchConfig& cfg) {
    presenter.present(scene.baseFrame, scene.context.glyphs.atlas,
                      scene.context.sprites.atlas, scene.clear);
    bool useHover = false;
    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        useHover = !useHover;
        const auto& frame = useHover ? scene.hoverFrame : scene.baseFrame;
        presenter.present(frame, scene.context.glyphs.atlas,
                          scene.context.sprites.atlas, scene.clear);
    });
    if (!useHover) {
        presenter.present(scene.hoverFrame, scene.context.glyphs.atlas,
                          scene.context.sprites.atlas, scene.clear);
    }
    return stats;
}

Json::Object benchSwPresent1080p(const gfx::FontFace& font, const BenchConfig& cfg) {
    Present1080pScene scene(font);
    const auto handle = makeHeadless1080pHandle();

    gfx::SoftwareBackend fullSw;
    fullSw.resize(1920, 1080, gfx::FramebufferFormat::RGBA8);
    const auto fullStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        fullSw.render(scene.hoverFrame, scene.context.glyphs.atlas,
                      scene.context.sprites.atlas, scene.clear);
    });

    window::SoftwarePresenter stPres(handle);
    stPres.setThreadPool(nullptr);
    const auto incStats = benchPresenterIncremental(stPres, scene, cfg);

    std::uint64_t stDigest = 0;
    const auto digestStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        stDigest = stPres.backend().frameDigest();
    });

    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 2u, 8u);
    ThreadPool pool(threads);
    gfx::SoftwareBackend mtFullSw;
    mtFullSw.resize(1920, 1080, gfx::FramebufferFormat::RGBA8);
    mtFullSw.setThreadPool(&pool);
    const auto mtFullStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        mtFullSw.render(scene.hoverFrame, scene.context.glyphs.atlas,
                        scene.context.sprites.atlas, scene.clear);
    });

    window::SoftwarePresenter mtPres(handle, &pool);
    const auto mtIncStats = benchPresenterIncremental(mtPres, scene, cfg);

    const std::uint64_t fullDigest = fullSw.frameDigest();
    const std::uint64_t mtDigest = mtFullSw.frameDigest();
    const std::uint64_t mtIncDigest = mtPres.backend().frameDigest();
    const bool digestMatch = stDigest != 0 && stDigest == fullDigest &&
                             fullDigest == mtDigest && mtIncDigest == fullDigest;

    auto obj = makeTimingObject(incStats);
    obj["full_p50_us"] = fullStats.p50_us;
    obj["full_p95_us"] = fullStats.p95_us;
    obj["inc_p50_us"] = incStats.p50_us;
    obj["inc_p95_us"] = incStats.p95_us;
    obj["digest_p50_us"] = digestStats.p50_us;
    obj["digest_p95_us"] = digestStats.p95_us;
    obj["mt_threads"] = jsonInt(threads);
    obj["mt_full_p50_us"] = mtFullStats.p50_us;
    obj["mt_full_p95_us"] = mtFullStats.p95_us;
    obj["mt_inc_p50_us"] = mtIncStats.p50_us;
    obj["mt_inc_p95_us"] = mtIncStats.p95_us;
    obj["digestMatch"] = jsonInt(digestMatch ? 1 : 0);
    return obj;
}

void populateReactiveGraph(const Observable<int>& source,
                           std::vector<Computed<int>>& nodes,
                           std::vector<ScopedConnection>& subs,
                           std::size_t nodeCount,
                           std::uint64_t& delivered,
                           std::int64_t& checksum) {
    const std::size_t firstLayer = std::max<std::size_t>(1, nodeCount / 10);
    nodes.reserve(nodeCount);
    subs.reserve(nodeCount);
    for (std::size_t i = 0; i < firstLayer; ++i) {
        const int offset = static_cast<int>(i);
        nodes.emplace_back([&source, offset] { return source.get() * 2 + offset; }, source);
        (void)nodes.back().get();
        subs.push_back(nodes.back().subscribe([&delivered, &checksum](int value) {
            ++delivered;
            checksum += value;
        }));
    }
    for (std::size_t i = firstLayer; i < nodeCount; ++i) {
        const auto& parent = nodes[i % firstLayer];
        const int offset = static_cast<int>(i);
        nodes.emplace_back([&parent, &source, offset] {
            return parent.get() + source.get() + offset;
        }, parent, source);
        (void)nodes.back().get();
        subs.push_back(nodes.back().subscribe([&delivered, &checksum](int value) {
            ++delivered;
            checksum += value;
        }));
    }
}

Json::Object benchReactive10kFanout(const BenchConfig& cfg) {
    const std::size_t nodeCount = cfg.smoke ? 1000 : 10000;
    Observable<int> source(0);
    std::vector<Computed<int>> nodes;
    std::vector<ScopedConnection> subs;
    std::uint64_t delivered = 0;
    std::int64_t checksum = 0;
    populateReactiveGraph(source, nodes, subs, nodeCount, delivered, checksum);

    int step = 0;
    std::uint64_t lastDelivered = 0;
    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        const std::uint64_t before = delivered;
        {
            ReactiveBatch batch;
            source.set(step * 2 + 1);
            source.set(step * 2 + 2);
        }
        ++step;
        lastDelivered = delivered - before;
    });

    auto obj = makeTimingObject(stats);
    obj["nodes"] = jsonInt(nodeCount);
    obj["notificationsPerIter"] = jsonInt(lastDelivered);
    obj["checksum"] = Json(checksum);
    return obj;
}

std::string buildMixedBidiParagraph(std::size_t wordCount) {
    // Mix Latin (with kerning/ligature pairs), digits, and Hebrew RTL words
    // covered by test_sans.ttf so BiDi, UAX #14, and OpenType shaping all run
    // on non-zero glyphs.
    static constexpr std::array<std::string_view, 12> kWords{
        "Nuski",
        "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d",
        "layout",
        "2026",
        "\xd7\xa2\xd7\x91\xd7\xa8\xd7\x99\xd7\xaa",
        "(alpha-beta)",
        "1920x1080",
        "\xd7\x91\xd7\x93\xd7\x99\xd7\xa7\xd7\x94",
        "office,",
        "\xd7\xaa\xd7\xa6\xd7\x95\xd7\x92\xd7\x94",
        "42.5%",
        "AVATAR.",
    };
    std::string out;
    out.reserve(wordCount * 10);
    for (std::size_t i = 0; i < wordCount; ++i) {
        if (i > 0) out.push_back((i % 24 == 0) ? '\n' : ' ');
        out.append(kWords[i % kWords.size()]);
    }
    return out;
}

std::size_t countNonZeroGlyphs(const gfx::ParagraphLayout& layout) noexcept {
    std::size_t count = 0;
    for (const auto& line : layout.lines) {
        for (const auto& g : line.run.glyphs) {
            if (g.glyph_id != 0) ++count;
        }
    }
    return count;
}

Json::Object benchBidiShaping1kWords(const gfx::FontFace& font, const BenchConfig& cfg) {
    const std::size_t wordCount = cfg.smoke ? 100 : 1000;
    const std::string paragraph = buildMixedBidiParagraph(wordCount);
    gfx::TextShapeParams params;
    params.direction = gfx::BidiDirection::Auto;

    std::size_t lineCount = 0;
    std::size_t nonZeroGlyphs = 0;
    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        const auto layout = gfx::TextLayout::wrap(paragraph, font, 15.0, 520.0, params, 1.0);
        lineCount = layout.lines.size();
        nonZeroGlyphs = countNonZeroGlyphs(layout);
    });
    if (nonZeroGlyphs == 0) {
        throw std::runtime_error("bidi_shaping_1k_words produced zero non-zero glyphs");
    }

    auto obj = makeTimingObject(stats);
    obj["lines"] = jsonInt(lineCount);
    obj["words"] = jsonInt(wordCount);
    obj["nonZeroGlyphs"] = jsonInt(nonZeroGlyphs);
    return obj;
}

Json::Object timeNarrowWrap(const gfx::FontFace& font, const BenchConfig& cfg,
                            std::size_t repeats, bool mixed) {
    std::string text;
    text.reserve(repeats * 6);
    for (std::size_t i = 0; i < repeats; ++i)
        text.append(mixed ? "\xc2\xad\xe2\x80\x8c" "A" : "\xc2\xad");
    if (!mixed) text.push_back('A');
    const auto timing = runTimed(cfg.warmup, cfg.iterations, [&] {
        const auto layout = gfx::TextLayout::wrap(text, font, 14, 4.0, 1.0);
        if (layout.lines.size() != (mixed ? repeats : 1) || layout.lines.back().endByte != text.size())
            throw std::runtime_error("Narrow wrapping did not consume the entire input");
    });
    auto result = makeTimingObject(timing);
    result["repeats"] = jsonInt(repeats);
    return result;
}

Json::Object benchNarrowWrap(const gfx::FontFace& font, const BenchConfig& cfg) {
    const std::size_t count = cfg.smoke ? 100 : 5000;
    return {
        {"softShort", timeNarrowWrap(font, cfg, count, false)},
        {"softFull", timeNarrowWrap(font, cfg, count * 4, false)},
        {"mixedShort", timeNarrowWrap(font, cfg, count / 4, true)},
        {"mixedFull", timeNarrowWrap(font, cfg, count, true)},
    };
}

std::shared_ptr<std::vector<canvas::Sample>> buildChartSamples(std::size_t count) {
    auto samples = std::make_shared<std::vector<canvas::Sample>>();
    samples->reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double x = static_cast<double>(i);
        const double y = std::sin(x * 0.01) * 50.0 + std::cos(x * 0.0017) * 20.0;
        samples->push_back({x, y});
    }
    return samples;
}

void paintCanvasOverlay(gfx::Painter& painter, ui::UiContext& context) {
    canvas::Canvas2D c(painter, context.glyphs.atlas, context.sprites.atlas,
                       {0.f, 0.f, 200.f, 120.f});
    c.beginPath();
    c.moveTo(8.f, 104.f);
    c.cubicTo(56.f, 16.f, 128.f, 112.f, 192.f, 24.f);
    c.lineTo(192.f, 108.f);
    c.lineTo(8.f, 108.f);
    c.close();
    c.fill(canvas::linearGradient({8.f, 16.f}, {192.f, 108.f},
                                  {{0.f, {42, 135, 240, 170}},
                                   {1.f, {16, 185, 129, 170}}}));

    c.beginPath();
    c.ellipse(148.f, 44.f, 24.f, 24.f);
    c.fill(canvas::radialGradient({148.f, 44.f}, 24.f,
                                  {{0.f, {255, 210, 80, 210}},
                                   {1.f, {240, 90, 40, 0}}}));

    c.beginPath();
    c.moveTo(12.f, 92.f);
    c.cubicTo(64.f, 24.f, 124.f, 96.f, 188.f, 28.f);
    gfx::StrokeStyle style;
    style.width = 2.f;
    style.cap = gfx::LineCap::Round;
    style.join = gfx::LineJoin::Round;
    style.dashes = {6.f, 4.f};
    c.stroke(gfx::Rgba8{20, 48, 92, 230}, style);
}

Json::Object benchCanvasChart100kM4(const gfx::FontFace& font, const BenchConfig& cfg) {
    const std::size_t pointCount = cfg.smoke ? 10000 : 100000;
    const auto samples = buildChartSamples(pointCount);
    ui::UiContext context(font);
    canvas::ChartView chart;
    chart.semanticId = "bench/chart";
    canvas::Series series;
    series.name = "Telemetry";
    series.samples = samples;
    series.color = {42, 135, 240, 255};
    series.type = canvas::ChartType::Line;
    series.width = 1.5f;
    chart.setSeries({std::move(series)});

    gfx::DrawList drawList;
    std::size_t primCount = 0;
    std::size_t lttbCount = 0;
    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        chart.setDownsampling(canvas::Downsampling::M4);
        context.RenderFrame(chart, drawList, 800.f, 400.f, 1.f);
        const auto lttbPts = canvas::lttb(*samples, 256);
        lttbCount = lttbPts.size();
        gfx::Painter overlay(drawList);
        paintCanvasOverlay(overlay, context);
        primCount = drawList.prims().size();
    });

    auto obj = makeTimingObject(stats);
    obj["points"] = jsonInt(pointCount);
    obj["prims"] = jsonInt(primCount);
    obj["lttbPoints"] = jsonInt(lttbCount);
    return obj;
}

struct TempDirGuard {
    std::filesystem::path path;

    TempDirGuard() {
        static std::atomic<std::uint64_t> counter{0};
        std::random_device rd;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto seq = counter.fetch_add(1, std::memory_order_relaxed);
        const std::string name = "nuski_bench_store_" + std::to_string(stamp) + "_" +
                                 std::to_string(rd()) + "_" + std::to_string(seq);
        path = std::filesystem::temp_directory_path() / name;
        std::filesystem::create_directories(path);
    }

    TempDirGuard(const TempDirGuard&) = delete;
    TempDirGuard& operator=(const TempDirGuard&) = delete;

    ~TempDirGuard() noexcept {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    }
};

void commitStoreTransactions(const std::filesystem::path& walPath, std::size_t txCount) {
    store::Store db(walPath);
    for (std::size_t i = 0; i < txCount; ++i) {
        store::Transaction tx;
        const auto idx = std::to_string(i);
        tx.put("k/" + idx, "payload-" + idx);
        if ((i & 3u) == 0u) {
            tx.putJson("doc/" + idx, Json::Object{{"seq", jsonInt(i)}, {"ok", true}});
        }
        db.commit(tx);
    }
}

bool verifyStoreRecovery(const std::filesystem::path& walPath, std::size_t txCount) {
    store::Store db(walPath);
    const auto snap = db.snapshot();
    const auto first = snap.get("k/0");
    const auto last = snap.get("k/" + std::to_string(txCount - 1));
    return first.has_value() && last.has_value();
}

Json::Object benchStoreWal1kTx(const BenchConfig& cfg) {
    const std::size_t txCount = cfg.smoke ? 100 : 1000;
    const int commitWarmup = cfg.smoke ? 0 : 1;
    const int commitIters = cfg.smoke ? 1 : 5;
    TempDirGuard tempDir;

    std::size_t runIndex = 0;
    std::filesystem::path lastWal;
    const auto commitStats = runTimed(commitWarmup, commitIters, [&] {
        const auto runDir = tempDir.path / ("run_" + std::to_string(runIndex++));
        std::filesystem::create_directories(runDir);
        lastWal = runDir / "bench.wal";
        commitStoreTransactions(lastWal, txCount);
    });

    bool recoveredOk = false;
    const auto recoveryStats = runTimed(cfg.warmup, cfg.iterations, [&] {
        recoveredOk = verifyStoreRecovery(lastWal, txCount);
    });

    auto obj = makeTimingObject(commitStats);
    obj["commit_1k_p50_us"] = commitStats.p50_us;
    obj["commit_1k_p95_us"] = commitStats.p95_us;
    obj["recovery_p50_us"] = recoveryStats.p50_us;
    obj["recovery_p95_us"] = recoveryStats.p95_us;
    obj["txCount"] = jsonInt(txCount);
    obj["recovered"] = jsonInt(recoveredOk ? 1 : 0);
    return obj;
}

std::shared_ptr<const ui::SemanticSnapshot> buildSemanticSnapshot1k(std::size_t totalNodes) {
    auto snap = std::make_shared<ui::SemanticSnapshot>();
    snap->windowGeneration = 1;
    snap->revision = 1;
    snap->layoutRevision = 1;
    snap->rootId = 1;
    snap->nodes.reserve(totalNodes);

    ui::A11yNode root;
    root.id = 1;
    root.semanticId = "a11y/root";
    root.role = ui::SemanticRole::Window;
    root.name = "BenchWindow";
    root.states.enabled = true;
    root.bounds = {0.f, 0.f, 1280.f, 720.f};
    root.clippedBounds = root.bounds;
    root.children.reserve(totalNodes > 0 ? totalNodes - 1 : 0);
    for (std::size_t i = 2; i <= totalNodes; ++i) {
        root.children.push_back(static_cast<ui::NodeId>(i));
    }
    snap->nodes.push_back(std::move(root));

    for (std::size_t i = 2; i <= totalNodes; ++i) {
        ui::A11yNode child;
        child.id = static_cast<ui::NodeId>(i);
        child.parentId = 1;
        child.semanticId = "a11y/item/" + std::to_string(i);
        child.role = ui::SemanticRole::Button;
        child.name = "Item " + std::to_string(i);
        child.states.enabled = true;
        child.states.focusable = true;
        child.actions = ui::actionBit(ui::SemanticAction::Click);
        child.bounds = {8.f, static_cast<float>(i * 20), 200.f, 18.f};
        child.clippedBounds = child.bounds;
        snap->nodes.push_back(std::move(child));
    }
    return snap;
}

a11y::dbus::Message buildWireChildrenReply(std::size_t childCount) {
    using a11y::dbus::Message;
    using a11y::dbus::Value;
    std::vector<Value> refs;
    refs.reserve(childCount);
    for (std::size_t i = 0; i < childCount; ++i) {
        const std::string path = "/org/a11y/atspi/accessible/" + std::to_string(i + 2);
        refs.push_back(Value::structure({Value::text(":1.99"), Value::text(path, 'o')}));
    }
    Message reply;
    reply.type = a11y::dbus::Type::Return;
    reply.serial = 2;
    reply.replySerial = 1;
    reply.destination = ":1.1";
    reply.body.push_back(Value::array("(so)", std::move(refs)));
    return reply;
}

TimingStats benchDbusWireRoundTrip(const BenchConfig& cfg, std::size_t childCount,
                                   std::size_t& decodedCount) {
    const auto templateReply = buildWireChildrenReply(childCount);
    return runTimed(cfg.warmup, cfg.iterations, [&] {
        const auto encoded = a11y::dbus::encode(templateReply);
        const auto decoded = a11y::dbus::decode(encoded);
        ensure(decoded.has_value() && decoded->body.size() == 1, "D-Bus wire decode failed");
        decodedCount = decoded->body[0].items.size();
    });
}

#if defined(__linux__)
struct ScopedFd {
    int fd{-1};
    explicit ScopedFd(int value = -1) noexcept : fd(value) {}
    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;
    ~ScopedFd() noexcept {
        if (fd >= 0) ::close(fd);
    }
    int release() noexcept { return std::exchange(fd, -1); }
};

void sendChunkLoop(int fd, std::span<const std::uint8_t> bytes, EventLoop& loop) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!bytes.empty()) {
        const ssize_t n = ::send(fd, bytes.data(), bytes.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n > 0) {
            bytes = bytes.subspan(static_cast<std::size_t>(n));
            continue;
        }
        const bool retry = n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK);
        ensure(retry && std::chrono::steady_clock::now() < deadline, "D-Bus socket send failed");
        loop.runOnce(1);
    }
}

struct MockDbusPeer {
    EventLoop& loop;
    ScopedFd sock;
    int phase{0};
    std::string authBuf;
    a11y::dbus::StreamParser parser;
    std::uint32_t nextSerial{1};
    std::vector<a11y::dbus::Message> incoming;

    MockDbusPeer(EventLoop& l, int fd) : loop(l), sock(fd) {}

    void sendText(std::string_view text) {
        const auto* ptr = reinterpret_cast<const std::uint8_t*>(text.data());
        sendChunkLoop(sock.fd, {ptr, text.size()}, loop);
    }

    void sendMessage(a11y::dbus::Message msg) {
        msg.serial = nextSerial++;
        const auto bytes = a11y::dbus::encode(msg);
        ensure(!bytes.empty(), "Mock D-Bus encode failed");
        sendChunkLoop(sock.fd, bytes, loop);
    }

    void sendReply(const a11y::dbus::Message& req, std::vector<a11y::dbus::Value> body) {
        sendMessage(req.reply(std::move(body)));
    }

    void consumeBegin() {
        const auto pos = authBuf.find(std::string_view("BEGIN\r\n"));
        if (pos == std::string::npos) return;
        authBuf.erase(0, pos + 7);
        phase = 2;
        if (authBuf.empty()) return;
        const auto* ptr = reinterpret_cast<const std::uint8_t*>(authBuf.data());
        ensure(parser.feed({ptr, authBuf.size()}, incoming), "Mock D-Bus parser failed");
        authBuf.clear();
    }

    void consumeChunk(std::span<const std::uint8_t> chunk) {
        if (phase == 2) {
            ensure(parser.feed(chunk, incoming), "Mock D-Bus parser failed");
            return;
        }
        authBuf.append(reinterpret_cast<const char*>(chunk.data()), chunk.size());
        if (phase == 0) {
            const auto pos = authBuf.find(std::string_view("\r\n"));
            if (pos == std::string::npos) return;
            authBuf.erase(0, pos + 2);
            sendText("OK 0123456789abcdef0123456789abcdef\r\n");
            phase = 1;
        }
        consumeBegin();
    }

    bool drainReadable() {
        bool gotAny = false;
        std::array<std::uint8_t, 16384> buf{};
        for (;;) {
            const ssize_t n = ::recv(sock.fd, buf.data(), buf.size(), MSG_DONTWAIT);
            if (n > 0) {
                gotAny = true;
                consumeChunk({buf.data(), static_cast<std::size_t>(n)});
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            return gotAny;
        }
    }

    std::vector<a11y::dbus::Message> takeMessages() {
        std::vector<a11y::dbus::Message> out;
        out.swap(incoming);
        return out;
    }
};

void handleMockSessionMessage(MockDbusPeer& peer, const a11y::dbus::Message& msg) {
    using a11y::dbus::Value;
    if (msg.member == "Hello") {
        peer.sendReply(msg, {Value::text(":1.42")});
    } else if (msg.member == "Get") {
        peer.sendReply(msg, {Value::variant(Value::boolean(true))});
    } else if (msg.member == "GetAddress") {
        peer.sendReply(msg, {Value::text("unix:path=/tmp/bench-a11y")});
    }
}

void handleMockAccessHandshake(MockDbusPeer& peer, const a11y::dbus::Message& msg) {
    using a11y::dbus::Value;
    if (msg.member == "Hello") {
        peer.sendReply(msg, {Value::text(":1.99")});
    } else if (msg.member == "Embed") {
        peer.sendReply(msg, {Value::structure({
            Value::text("org.a11y.atspi.Registry"),
            Value::text("/org/a11y/atspi/accessible/root", 'o'),
        })});
    }
}

void activateAtspiBridge(EventLoop& loop, a11y::AtspiBridge& bridge,
                         MockDbusPeer& sessionPeer, MockDbusPeer& accessPeer) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!bridge.active() && std::chrono::steady_clock::now() < deadline) {
        loop.runOnce(1);
        sessionPeer.drainReadable();
        for (const auto& m : sessionPeer.takeMessages()) handleMockSessionMessage(sessionPeer, m);
        accessPeer.drainReadable();
        for (const auto& m : accessPeer.takeMessages()) handleMockAccessHandshake(accessPeer, m);
    }
    ensure(bridge.active(), "AtspiBridge failed to reach Ready state");
}

std::optional<std::size_t> extractChildrenReply(MockDbusPeer& peer, std::uint32_t serial) {
    for (const auto& msg : peer.takeMessages()) {
        if (msg.replySerial != serial) continue;
        ensure(msg.type == a11y::dbus::Type::Return && msg.body.size() == 1,
               "AT-SPI GetChildren returned unexpected reply");
        return msg.body[0].items.size();
    }
    return std::nullopt;
}

std::size_t queryAtspiGetChildrenOnce(EventLoop& loop, MockDbusPeer& accessPeer) {
    auto req = a11y::dbus::Message::call(":1.99", "/org/a11y/atspi/accessible/root",
                                         "org.a11y.atspi.Accessible", "GetChildren");
    req.sender = ":1.1";
    const std::uint32_t serial = accessPeer.nextSerial;
    accessPeer.sendMessage(std::move(req));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        const bool worked = loop.runOnce(0);
        const bool got = accessPeer.drainReadable();
        if (const auto count = extractChildrenReply(accessPeer, serial)) return *count;
        if (!worked && !got) loop.runOnce(1);
    }
    throw std::runtime_error("Timed out waiting for AT-SPI GetChildren reply");
}

std::pair<int, int> makeSocketPair() {
    int fds[2]{-1, -1};
    ensure(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, fds) == 0,
           "socketpair failed");
    return {fds[0], fds[1]};
}

TimingStats benchAtspiSocketGetChildren(const std::shared_ptr<const ui::SemanticSnapshot>& snap,
                                        const BenchConfig& cfg,
                                        std::size_t& returnedChildren) {
    EventLoop loop;
    auto [sessionBridgeFd, sessionPeerFd] = makeSocketPair();
    ScopedFd sessionGuard(sessionBridgeFd);
    MockDbusPeer sessionPeer(loop, sessionPeerFd);
    auto [accessBridgeFd, accessPeerFd] = makeSocketPair();
    ScopedFd accessGuard(accessBridgeFd);
    MockDbusPeer accessPeer(loop, accessPeerFd);

    a11y::AtspiBridge bridge(loop, [](const ui::SemanticActionRequest&) { return false; });
    ensure(bridge.start(sessionGuard.release(), accessGuard.release()),
           "AtspiBridge::start failed");
    activateAtspiBridge(loop, bridge, sessionPeer, accessPeer);
    bridge.onSnapshot(snap, nullptr);

    const auto stats = runTimed(cfg.warmup, cfg.iterations, [&] {
        returnedChildren = queryAtspiGetChildrenOnce(loop, accessPeer);
    });
    bridge.stop();
    return stats;
}
#endif

Json::Object benchAtspi1kGetChildren(const BenchConfig& cfg) {
    constexpr std::size_t kNodeCount = 1000;
    const auto snapshot = buildSemanticSnapshot1k(kNodeCount);
    std::size_t wireChildren = 0;
    const auto wireStats = benchDbusWireRoundTrip(cfg, kNodeCount, wireChildren);

#if defined(__linux__)
    std::size_t socketChildren = 0;
    const auto stats = benchAtspiSocketGetChildren(snapshot, cfg, socketChildren);
    ensure(socketChildren == kNodeCount - 1, "AT-SPI GetChildren child count mismatch");
    const bool socketBacked = true;
#else
    const auto stats = wireStats;
    const bool socketBacked = false;
#endif

    auto obj = makeTimingObject(stats);
    obj["nodes"] = jsonInt(snapshot->nodes.size());
    obj["wire_p50_us"] = wireStats.p50_us;
    obj["wire_p95_us"] = wireStats.p95_us;
    obj["wireChildren"] = jsonInt(wireChildren);
    obj["socketBacked"] = jsonInt(socketBacked ? 1 : 0);
    return obj;
}

void ensure(bool ok, std::string_view message) {
    if (!ok) throw std::runtime_error(std::string(message));
}

const Json::Object& requireObject(const Json& value, std::string_view label) {
    const auto* obj = value.getIf<Json::Object>();
    if (!obj) throw std::runtime_error(std::string(label) + ": expected JSON object");
    return *obj;
}

const Json& requireKey(const Json::Object& obj, std::string_view key, std::string_view ctx) {
    const auto it = obj.find(std::string(key));
    if (it == obj.end()) {
        throw std::runtime_error(std::string(ctx) + ": missing key " + std::string(key));
    }
    return it->second;
}

std::int64_t requireInt(const Json::Object& obj, std::string_view key, std::string_view ctx) {
    const auto& value = requireKey(obj, key, ctx);
    const auto* integer = value.getIf<std::int64_t>();
    if (!integer) {
        throw std::runtime_error(std::string(ctx) + "." + std::string(key) + ": expected integer");
    }
    return *integer;
}

double requireNumber(const Json::Object& obj, std::string_view key, std::string_view ctx) {
    const auto& value = requireKey(obj, key, ctx);
    if (const auto* number = value.getIf<double>()) return *number;
    if (const auto* integer = value.getIf<std::int64_t>()) return static_cast<double>(*integer);
    throw std::runtime_error(std::string(ctx) + "." + std::string(key) + ": expected number");
}

void validateTiming(const Json::Object& obj, std::string_view name) {
    const double p50 = requireNumber(obj, "p50_us", name);
    const double p95 = requireNumber(obj, "p95_us", name);
    const double p99 = requireNumber(obj, "p99_us", name);
    const auto iters = requireInt(obj, "iterations", name);
    ensure(std::isfinite(p50), "non-finite p50_us");
    ensure(p50 >= 0.0, "negative p50_us");
    ensure(p95 >= p50, "p95_us < p50_us");
    ensure(p99 >= p95, "p99_us < p95_us");
    ensure(iters > 0, "iterations must be positive");
}

void validateWrappedEditor(const Json::Object& obj) {
    constexpr std::string_view name = "wrapped_editor_100_lines";
    validateTiming(obj, name);
    for (const auto key : {"moveCaret", "append", "resize"})
        validateTiming(requireObject(requireKey(obj, key, name), key), key);
    ensure(requireInt(obj, "bytes", name) > 0, "wrapped editor has no document");
    ensure(requireInt(obj, "prims", name) > 0, "wrapped editor has no output");
}

void validateWidgetTree(const Json::Object& obj) {
    constexpr std::string_view name = "widget_tree_1k_build";
    validateTiming(obj, name);
    ensure(requireInt(obj, "prims", name) > 0, "prims must be positive");
    ensure(requireInt(obj, "warmShapeMisses", name) == 0, "warmShapeMisses != 0");
    ensure(requireInt(obj, "warmEllipsizeMisses", name) == 0, "warmEllipsizeMisses != 0");
    ensure(requireInt(obj, "warmRasterizations", name) == 0, "warmRasterizations != 0");
    const auto iterations = requireInt(obj, "iterations", name);
    ensure(requireInt(obj, "retainedHits", name) == iterations, "incomplete frame reuse");
    ensure(requireInt(obj, "layoutPasses", name) == 0, "warm layout pass");
    ensure(requireInt(obj, "allocations", name) == 0, "warm heap allocation");
    const auto bytes = requireInt(obj, "prims", name) * iterations * std::int64_t(sizeof(gfx::DrawPrim));
    ensure(requireInt(obj, "primBytesCopied", name) == bytes, "warm primitive copy budget");
    const double mutated50 = requireNumber(obj, "mutated_p50_us", name);
    const double mutated95 = requireNumber(obj, "mutated_p95_us", name);
    ensure(std::isfinite(mutated50), "non-finite mutated_p50_us");
    ensure(mutated50 >= 0.0, "negative mutated_p50_us");
    ensure(mutated95 >= mutated50, "mutated_p95_us < mutated_p50_us");
}

void validateMutation(const Json::Object& obj) {
    constexpr std::string_view name = "widget_tree_1k_mutation";
    validateTiming(obj, name);
    const auto iterations = requireInt(obj, "iterations", name);
    ensure(requireInt(obj, "retainedHits", name) == 0, "mutation ignored");
    ensure(requireInt(obj, "subtreeHits", name) >= 332 * iterations, "lost sibling reuse");
    ensure(requireInt(obj, "layoutPasses", name) <= iterations, "repeated layout");
    ensure(requireInt(obj, "reusedArrangements", name) >= 332 * iterations, "lost arrangement reuse");
    if (iterations >= 25)
        ensure(requireInt(obj, "allocations", name) <= 76 * iterations, "mutation allocation budget");
}

void validateSwDamage(const Json::Object& obj) {
    constexpr std::string_view name = "sw_1080p_full_vs_5pct_damage";
    validateTiming(obj, name);
    ensure(requireNumber(obj, "full_p50_us", name) >= 0.0, "negative full_p50_us");
    ensure(requireNumber(obj, "inc_p50_us", name) >= 0.0, "negative inc_p50_us");
    ensure(requireNumber(obj, "mt_full_p50_us", name) >= 0.0, "negative mt_full_p50_us");
    ensure(requireNumber(obj, "mt_full_p95_us", name) >= 0.0, "negative mt_full_p95_us");
    ensure(requireNumber(obj, "mt_inc_p50_us", name) >= 0.0, "negative mt_inc_p50_us");
    ensure(requireNumber(obj, "mt_inc_p95_us", name) >= 0.0, "negative mt_inc_p95_us");
    ensure(requireInt(obj, "mt_threads", name) >= 2, "mt_threads < 2");
    ensure(requireInt(obj, "mt_threads", name) <= 8, "mt_threads > 8");
    ensure(requireInt(obj, "damagedRects", name) > 0, "damagedRects must be positive");
    const double ratio = requireNumber(obj, "damagedAreaRatio", name);
    ensure(ratio > 0.0, "damagedAreaRatio must be > 0.0");
    ensure(ratio < 0.25, "damagedAreaRatio must be < 0.25");
}

void validateGlyphRaster(const Json::Object& obj) {
    constexpr std::string_view name = "glyph_raster_cold_vs_warm";
    validateTiming(obj, name);
    ensure(requireInt(obj, "coldRasterizations", name) > 0, "coldRasterizations must be positive");
    ensure(requireInt(obj, "warmRasterizations", name) == 0, "warmRasterizations != 0");
}

void validateAudit500(const Json::Object& obj) {
    constexpr std::string_view name = "audit_500_labels";
    validateTiming(obj, name);
    ensure(requireInt(obj, "labelCount", name) == 500, "labelCount != 500");
    ensure(requireInt(obj, "violations", name) == 0, "audit violations != 0");
}

void validateVirtualList(const Json::Object& obj) {
    constexpr std::string_view name = "virtual_list_100k_scroll";
    validateTiming(obj, name);
    ensure(requireInt(obj, "itemCount", name) == 100000, "itemCount != 100000");
    const auto visible = requireInt(obj, "visibleItems", name);
    ensure(visible > 0, "visibleItems must be > 0");
    ensure(visible < 100, "visibleItems must be < 100");
}

void validateTableView(const Json::Object& obj) {
    constexpr std::string_view name = "table_view_100k_scroll";
    validateTiming(obj, name);
    ensure(requireInt(obj, "rowCount", name) == 100000, "rowCount != 100000");
    const auto visible = requireInt(obj, "visibleRows", name);
    ensure(visible > 0, "visibleRows must be > 0");
    ensure(visible < 100, "visibleRows must be < 100");
}

void validateEventLoop(const Json::Object& obj) {
    constexpr std::string_view name = "event_loop_10k_burst";
    validateTiming(obj, name);
    ensure(requireInt(obj, "callbacksRan", name) >= 10000, "callbacksRan < 10000");
    ensure(requireInt(obj, "idleTimers", name) == 0, "idleTimers != 0");
}

void validateSwPresent(const Json::Object& obj) {
    constexpr std::string_view name = "sw_present_1080p";
    validateTiming(obj, name);
    ensure(std::isfinite(requireNumber(obj, "full_p50_us", name)), "non-finite full_p50_us");
    ensure(requireNumber(obj, "full_p50_us", name) >= 0.0, "negative full_p50_us");
    ensure(requireNumber(obj, "inc_p50_us", name) >= 0.0, "negative inc_p50_us");
    ensure(requireNumber(obj, "digest_p50_us", name) >= 0.0, "negative digest_p50_us");
    ensure(requireNumber(obj, "mt_full_p50_us", name) >= 0.0, "negative mt_full_p50_us");
    ensure(requireNumber(obj, "mt_inc_p50_us", name) >= 0.0, "negative mt_inc_p50_us");
    ensure(requireInt(obj, "mt_threads", name) >= 2, "mt_threads < 2");
    ensure(requireInt(obj, "digestMatch", name) == 1, "digestMatch != 1");
}

void validateReactive10k(const Json::Object& obj) {
    constexpr std::string_view name = "reactive_10k_fanout";
    validateTiming(obj, name);
    ensure(requireInt(obj, "nodes", name) == 1000, "reactive smoke nodes != 1000");
    ensure(requireInt(obj, "notificationsPerIter", name) == 1000, "notificationsPerIter != 1000");
}

void validateBidiShaping(const Json::Object& obj) {
    constexpr std::string_view name = "bidi_shaping_1k_words";
    validateTiming(obj, name);
    ensure(requireInt(obj, "words", name) == 100, "bidi smoke words != 100");
    ensure(requireInt(obj, "lines", name) > 1, "bidi lines must be > 1");
}

void validateCanvasChart(const Json::Object& obj) {
    constexpr std::string_view name = "canvas_chart_100k_m4";
    validateTiming(obj, name);
    ensure(requireInt(obj, "points", name) == 10000, "canvas smoke points != 10000");
    ensure(requireInt(obj, "prims", name) > 0, "canvas prims must be positive");
    ensure(requireInt(obj, "lttbPoints", name) > 0, "lttbPoints must be positive");
}

void validateStoreWal(const Json::Object& obj) {
    constexpr std::string_view name = "store_wal_1k_tx";
    validateTiming(obj, name);
    const double commit50 = requireNumber(obj, "commit_1k_p50_us", name);
    const double recovery50 = requireNumber(obj, "recovery_p50_us", name);
    ensure(std::isfinite(commit50), "non-finite commit_1k_p50_us");
    ensure(commit50 >= 0.0, "negative commit_1k_p50_us");
    ensure(std::isfinite(recovery50), "non-finite recovery_p50_us");
    ensure(recovery50 >= 0.0, "negative recovery_p50_us");
    ensure(requireInt(obj, "txCount", name) == 100, "store smoke txCount != 100");
    ensure(requireInt(obj, "recovered", name) == 1, "store recovered != 1");
}

void validateAtspi1k(const Json::Object& obj) {
    constexpr std::string_view name = "atspi_1k_getchildren";
    validateTiming(obj, name);
    ensure(requireInt(obj, "nodes", name) == 1000, "atspi nodes != 1000");
    ensure(requireInt(obj, "wireChildren", name) == 1000, "wireChildren != 1000");
    const double wire50 = requireNumber(obj, "wire_p50_us", name);
    const double wire95 = requireNumber(obj, "wire_p95_us", name);
    ensure(std::isfinite(wire50), "non-finite wire_p50_us");
    ensure(wire50 >= 0.0, "negative wire_p50_us");
    ensure(wire95 >= wire50, "wire_p95_us < wire_p50_us");
}

void validateWorkloadEntry(const Json::Object& obj, std::string_view name) {
    validateTiming(obj, name);
    ensure(requireInt(obj, "layoutPasses", name) >= 0, "layoutPasses < 0");
    ensure(requireInt(obj, "semanticPasses", name) >= 0, "semanticPasses < 0");
    ensure(requireInt(obj, "allocations", name) >= 0, "allocations < 0");
    ensure(requireInt(obj, "bytesAllocated", name) >= 0, "bytesAllocated < 0");
    (void)requireInt(obj, "liveBytesDelta", name);
    ensure(requireInt(obj, "peakLiveBytesDelta", name) >= 0, "peakLiveBytesDelta < 0");
}

void validateTableModelWorkload(const Json::Object& obj) {
    constexpr std::string_view name = "table_model_100k";
    ensure(requireInt(obj, "rowCount", name) == 2000, "table_model_100k smoke rowCount != 2000");
    for (const auto key : {"build", "scroll", "sort", "filter", "mutate",
                           "delayedPage128", "shiftSpan5k", "anchorStability"}) {
        validateWorkloadEntry(requireObject(requireKey(obj, key, name), key), key);
    }
    const auto& scroll = requireObject(requireKey(obj, "scroll", name), "scroll");
    ensure(requireInt(scroll, "visibleRows", "scroll") >= 0, "visibleRows < 0");
    const auto& filter = requireObject(requireKey(obj, "filter", name), "filter");
    ensure(requireInt(filter, "filteredRows", "filter") >= 0, "filteredRows < 0");
    const auto& span = requireObject(requireKey(obj, "shiftSpan5k", name), "shiftSpan5k");
    ensure(requireInt(span, "selectedCount", "shiftSpan5k") >= 0, "selectedCount < 0");
    const auto& anchor = requireObject(requireKey(obj, "anchorStability", name), "anchorStability");
    const auto matched = requireInt(anchor, "anchorTopKeyMatched", "anchorStability");
    ensure(matched == 0 || matched == 1, "anchorTopKeyMatched must be 0 or 1");
    const double drift = requireNumber(anchor, "anchorDriftPx", "anchorStability");
    ensure(std::isfinite(drift) && drift >= 0.0, "invalid anchorDriftPx");
}

void validateRichEditorWorkload(const Json::Object& obj) {
    constexpr std::string_view name = "rich_editor_400_blocks";
    ensure(requireInt(obj, "blockCount", name) == 40, "rich_editor_400_blocks smoke blockCount != 40");
    ensure(requireInt(obj, "bytes", name) > 0, "rich_editor_400_blocks bytes <= 0");
    for (const auto key : {"initialLayout", "repaint", "typing", "backspace",
                           "caretMove", "imePreedit", "undoBurst", "resizeZoom"}) {
        validateWorkloadEntry(requireObject(requireKey(obj, key, name), key), key);
    }
    const auto& undo = requireObject(requireKey(obj, "undoBurst", name), "undoBurst");
    (void)requireInt(undo, "undoLiveBytesDelta", "undoBurst");
    ensure(requireInt(undo, "undoPeakBytesDelta", "undoBurst") >= 0, "undoPeakBytesDelta < 0");
    ensure(requireInt(undo, "undoSteps", "undoBurst") >= 0, "undoSteps < 0");
    const auto& resize = requireObject(requireKey(obj, "resizeZoom", name), "resizeZoom");
    const double beforeY = requireNumber(resize, "scrollOffsetYBefore", "resizeZoom");
    const double afterY = requireNumber(resize, "scrollOffsetYAfter", "resizeZoom");
    ensure(std::isfinite(beforeY) && beforeY >= 0.0, "invalid scrollOffsetYBefore");
    ensure(std::isfinite(afterY) && afterY >= 0.0, "invalid scrollOffsetYAfter");
}

void validatePlainEditorWorkload(const Json::Object& obj) {
    constexpr std::string_view name = "plain_editor_4k_lines";
    ensure(requireInt(obj, "lineCount", name) == 400, "plain_editor_4k_lines smoke lineCount != 400");
    ensure(requireInt(obj, "bytes", name) > 0, "plain_editor_4k_lines bytes <= 0");
    for (const auto key : {"repaint", "moveCaret", "append", "midInsert", "multiEdit", "resize"}) {
        validateWorkloadEntry(requireObject(requireKey(obj, key, name), key), key);
    }
}

void validateMultiWindowWorkload(const Json::Object& obj) {
    constexpr std::string_view name = "multi_window_4_shared_text";
    for (const auto key : {"mutatingWindow", "idleSiblings", "atlasUploadSimulation"}) {
        validateWorkloadEntry(requireObject(requireKey(obj, key, name), key), key);
    }
    const auto& mutating = requireObject(requireKey(obj, "mutatingWindow", name), "mutatingWindow");
    ensure(requireInt(mutating, "glyphRasterizations", "mutatingWindow") >= 0, "glyphRasterizations < 0");
    const auto& idle = requireObject(requireKey(obj, "idleSiblings", name), "idleSiblings");
    ensure(requireInt(idle, "retainedHits", "idleSiblings") >= 0, "retainedHits < 0");
    const auto& atlas = requireObject(requireKey(obj, "atlasUploadSimulation", name), "atlasUploadSimulation");
    ensure(requireInt(atlas, "trackerBUploadBytes", "atlasUploadSimulation") >= 0, "trackerBUploadBytes < 0");
}

void validateLargeWorkloads(const Json::Object& obj) {
    constexpr std::string_view name = "large_workloads";
    validateTableModelWorkload(requireObject(requireKey(obj, "table_model_100k", name), "table_model_100k"));
    validateRichEditorWorkload(requireObject(requireKey(obj, "rich_editor_400_blocks", name), "rich_editor_400_blocks"));
    validatePlainEditorWorkload(requireObject(requireKey(obj, "plain_editor_4k_lines", name), "plain_editor_4k_lines"));
    validateMultiWindowWorkload(requireObject(requireKey(obj, "multi_window_4_shared_text", name), "multi_window_4_shared_text"));
}

void validateSmokeJson(std::string_view jsonText) {
    core::ParseError err;
    const auto parsed = Json::parse(jsonText, &err);
    ensure(parsed.has_value(), "JSON parse failed: " + err.message);
    const auto& root = requireObject(*parsed, "root");
    const auto& benches = requireObject(requireKey(root, "benchmarks", "root"), "benchmarks");
    const auto& narrow = requireObject(requireKey(benches, "narrow_wrap", "benchmarks"), "narrow_wrap");
    for (const auto key : {"softShort", "softFull", "mixedShort", "mixedFull"})
        validateTiming(requireObject(requireKey(narrow, key, "narrow_wrap"), key), key);
    validateWrappedEditor(requireObject(requireKey(benches, "wrapped_editor_100_lines", "benchmarks"),
                                        "wrapped_editor_100_lines"));
    validateWidgetTree(requireObject(requireKey(benches, "widget_tree_1k_build", "benchmarks"),
                                     "widget_tree_1k_build"));
    validateMutation(requireObject(requireKey(benches, "widget_tree_1k_mutation", "benchmarks"),
                                   "widget_tree_1k_mutation"));
    validateSwDamage(requireObject(requireKey(benches, "sw_1080p_full_vs_5pct_damage", "benchmarks"),
                                   "sw_1080p_full_vs_5pct_damage"));
    validateGlyphRaster(requireObject(requireKey(benches, "glyph_raster_cold_vs_warm", "benchmarks"),
                                      "glyph_raster_cold_vs_warm"));
    validateAudit500(requireObject(requireKey(benches, "audit_500_labels", "benchmarks"),
                                   "audit_500_labels"));
    validateVirtualList(requireObject(requireKey(benches, "virtual_list_100k_scroll", "benchmarks"),
                                      "virtual_list_100k_scroll"));
    validateTableView(requireObject(requireKey(benches, "table_view_100k_scroll", "benchmarks"),
                                    "table_view_100k_scroll"));
    validateEventLoop(requireObject(requireKey(benches, "event_loop_10k_burst", "benchmarks"),
                                    "event_loop_10k_burst"));
    validateSwPresent(requireObject(requireKey(benches, "sw_present_1080p", "benchmarks"),
                                    "sw_present_1080p"));
    validateReactive10k(requireObject(requireKey(benches, "reactive_10k_fanout", "benchmarks"),
                                      "reactive_10k_fanout"));
    validateBidiShaping(requireObject(requireKey(benches, "bidi_shaping_1k_words", "benchmarks"),
                                      "bidi_shaping_1k_words"));
    validateCanvasChart(requireObject(requireKey(benches, "canvas_chart_100k_m4", "benchmarks"),
                                      "canvas_chart_100k_m4"));
    validateStoreWal(requireObject(requireKey(benches, "store_wal_1k_tx", "benchmarks"),
                                   "store_wal_1k_tx"));
    validateAtspi1k(requireObject(requireKey(benches, "atspi_1k_getchildren", "benchmarks"),
                                  "atspi_1k_getchildren"));
    validateLargeWorkloads(requireObject(requireKey(benches, "large_workloads", "benchmarks"),
                                         "large_workloads"));
}

Json buildReport(const gfx::FontFace& font, const BenchConfig& cfg) {
    Json::Object benchmarks;
    benchmarks["wrapped_editor_100_lines"] = benchWrappedEditor(font, cfg);
    benchWidgetTree1k(benchmarks, font, cfg);
    benchmarks["sw_1080p_full_vs_5pct_damage"] = benchSw1080pDamage(font, cfg);
    benchmarks["glyph_raster_cold_vs_warm"] = benchGlyphRaster(font, cfg);
    benchmarks["audit_500_labels"] = benchAudit500Labels(font, cfg);
    benchmarks["virtual_list_100k_scroll"] = benchVirtualList100k(font, cfg);
    benchmarks["table_view_100k_scroll"] = benchTableView100k(font, cfg);
    benchmarks["event_loop_10k_burst"] = benchEventLoop10k(cfg);
    benchmarks["sw_present_1080p"] = benchSwPresent1080p(font, cfg);
    benchmarks["reactive_10k_fanout"] = benchReactive10kFanout(cfg);
    benchmarks["bidi_shaping_1k_words"] = benchBidiShaping1kWords(font, cfg);
    benchmarks["narrow_wrap"] = benchNarrowWrap(font, cfg);
    benchmarks["canvas_chart_100k_m4"] = benchCanvasChart100kM4(font, cfg);
    benchmarks["store_wal_1k_tx"] = benchStoreWal1kTx(cfg);
    benchmarks["atspi_1k_getchildren"] = benchAtspi1kGetChildren(cfg);
    benchmarks["large_workloads"] = benchLargeWorkloads(font, cfg);
    return Json::Object{
        {"mode", cfg.smoke ? "smoke" : "benchmark"},
        {"benchmarks", std::move(benchmarks)},
    };
}

} // namespace

int main(int argc, char** argv) {
    try {
        const auto cfg = parseArgs(argc, argv);
        if (!cfg) return 2;
        const auto font = loadBenchFont();
        const auto report = buildReport(font, *cfg);
        const std::string jsonText = report.serialize(2);
        std::cout << jsonText << '\n';
        if (cfg->smoke) validateSmokeJson(jsonText);
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "bench_nuski error: " << ex.what() << '\n';
        return 1;
    }
}
