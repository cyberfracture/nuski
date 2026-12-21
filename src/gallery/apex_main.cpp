// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/a11y/platform_a11y.h>
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/live_session.h>
#include <nuski/agent/trace_runner.h>
#include <nuski/canvas/canvas2d.h>
#include <nuski/canvas/chart_view.h>
#include <nuski/core/cli.h>
#include <nuski/core/fs.h>
#include <nuski/core/reactive.h>
#include <nuski/devtools/inspector.h>
#include <nuski/dock/dock_workspace.h>
#include <nuski/gpu/gpu_presenter.h>
#include <nuski/i18n/i18n.h>
#include <nuski/net/net.h>
#include <nuski/pdf/pdf_writer.h>
#include <nuski/store/store.h>
#include <nuski/ui/animation.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/text_controls.h>
#include <nuski/window/window_manager.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::ui;
using Json = core::JsonValue;

constexpr unsigned kWidth = 1280;
constexpr unsigned kHeight = 800;
constexpr std::size_t kTelemetrySamples = 12000;
constexpr std::size_t kNoteDisplayRows = 4;

class ScopedTempDir {
public:
    ScopedTempDir()
        : path_(std::filesystem::temp_directory_path() / ("nuski_apex_" + core::uuidV4())) {
        std::filesystem::create_directories(path_);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;

    const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

class CardPanel final : public FlexBox {
public:
    explicit CardPanel(Direction dir = Direction::Column, float itemGap = 3.f, float pad = 6.f)
        : FlexBox(dir, itemGap, pad) {
        role = SemanticRole::Panel;
    }

    void paint(Painter& p, UiContext& c) override {
        c.fill(p, bounds, c.theme.surfaceRaised, 6.f);
        c.outline(p, bounds, c.theme.border, 6.f, 1.f);
    }
};

struct SpringPreset {
    const char* name;
    float omega;
    float damping;
};

constexpr std::array<SpringPreset, 3> kSpringPresets{{
    {"Underdamped", 26.0f, 0.45f},
    {"Critical", 26.0f, 1.00f},
    {"Overdamped", 26.0f, 1.80f},
}};

struct LocaleSpec {
    const char* code;
    const char* label;
};

constexpr std::array<LocaleSpec, 4> kLocales{{
    {"en", "English"},
    {"ar", "Arabic"},
    {"pl", "Polish"},
    {"ja", "Japanese"},
}};

constexpr std::array<std::int64_t, 7> kSampleCounts{{0, 1, 2, 3, 11, 22, 100}};

std::string formatFixed2(float value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(value));
    return buf;
}

std::string summarizeSpring(std::size_t presetIndex) {
    const auto& preset = kSpringPresets[std::min(presetIndex, kSpringPresets.size() - 1)];
    SpringSolver solver(0.0f, 1.0f, 0.0f, preset.omega, preset.damping);
    const auto sample = solver.evaluate(0.12);
    return std::string(preset.name) + " (z=" + formatFixed2(preset.damping) +
           "): x=" + formatFixed2(sample.position) + " v=" + formatFixed2(sample.velocity);
}

i18n::MessageCatalog makeShowcaseCatalog() {
    static constexpr std::string_view kCatalogJson = R"json({
  "en": {
    "files": { "one": "{count} file", "other": "{count} files" }
  },
  "ar": {
    "files": {
      "zero": "{count} milaffat [zero]",
      "one": "{count} milaff [one]",
      "two": "{count} milaffan [two]",
      "few": "{count} milaffat [few]",
      "many": "{count} milaff [many]",
      "other": "{count} milaff [other]"
    }
  },
  "pl": {
    "files": {
      "one": "{count} plik [one]",
      "few": "{count} pliki [few]",
      "many": "{count} plikow [many]",
      "other": "{count} pliku [other]"
    }
  },
  "ja": {
    "files": { "other": "{count} ken [other]" }
  }
})json";
    i18n::MessageCatalog catalog;
    catalog.loadMultiLocaleJson(kCatalogJson);
    return catalog;
}

std::string formatLocaleSummary(const i18n::MessageCatalog& catalog, std::string_view code,
                                std::int64_t count) {
    const auto cat = i18n::pluralCardinal(code, count);
    const std::string dir = i18n::localeIsRtl(code) ? " (RTL)" : "";
    return std::string(code) + " [" + std::string(i18n::pluralCategoryName(cat)) + "]" + dir +
           ": " + catalog.formatPlural(code, "files", count);
}

void paintVectorBackdrop(canvas::Canvas2D& c, float w, float h) {
    c.beginPath();
    c.roundedRect({0.f, 0.f, w, h}, 8.f);
    c.fill(canvas::linearGradient({0.f, 0.f}, {w, h},
                                  {{0.0f, {24, 38, 72, 255}},
                                   {0.55f, {36, 74, 132, 255}},
                                   {1.0f, {20, 96, 118, 255}}}));
}

void paintVectorGlow(canvas::Canvas2D& c, float w, float h) {
    c.save();
    c.clipRect({0.f, 0.f, w, h});
    c.beginPath();
    c.ellipse(w * 0.80f, h * 0.32f, 44.f, 44.f);
    c.fill(canvas::radialGradient({w * 0.80f, h * 0.32f}, 44.f,
                                  {{0.0f, {255, 224, 130, 235}},
                                   {0.6f, {240, 146, 72, 130}},
                                   {1.0f, {240, 146, 72, 0}}}));
    c.restore();
}

void paintVectorWaves(canvas::Canvas2D& c, float w, float h) {
    c.beginPath();
    c.moveTo(0.f, h * 0.78f);
    c.cubicTo(w * 0.28f, h * 0.30f, w * 0.62f, h * 0.96f, w, h * 0.48f);
    c.lineTo(w, h);
    c.lineTo(0.f, h);
    c.close();
    c.fill(canvas::linearGradient({0.f, h * 0.35f}, {0.f, h},
                                  {{0.0f, {74, 198, 235, 165}},
                                   {1.0f, {32, 92, 168, 210}}}));

    gfx::StrokeStyle dashed{};
    dashed.width = 2.0f;
    dashed.cap = gfx::LineCap::Round;
    dashed.join = gfx::LineJoin::Round;
    dashed.dashes = {6.f, 4.f};
    c.beginPath();
    c.moveTo(14.f, h * 0.64f);
    c.cubicTo(w * 0.30f, h * 0.18f, w * 0.66f, h * 0.86f, w - 14.f, h * 0.38f);
    c.stroke(canvas::solid({248, 218, 118, 255}), dashed);
}

void paintVectorArcBadge(canvas::Canvas2D& c, float w, float h) {
    gfx::StrokeStyle ring{};
    ring.width = 2.5f;
    ring.cap = gfx::LineCap::Round;
    c.beginPath();
    c.arcTo(w * 0.12f, h * 0.44f, 22.f, -0.5f, 4.4f);
    c.stroke(canvas::solid({132, 238, 214, 255}), ring);
}

void paintApexVectorArt(canvas::Canvas2D& c, gfx::RectF bounds) {
    if (bounds.width <= 4.f || bounds.height <= 4.f) return;
    paintVectorBackdrop(c, bounds.width, bounds.height);
    paintVectorGlow(c, bounds.width, bounds.height);
    paintVectorWaves(c, bounds.width, bounds.height);
    paintVectorArcBadge(c, bounds.width, bounds.height);
}

std::vector<canvas::Series> makeTelemetrySeries() {
    auto throughput = std::make_shared<std::vector<canvas::Sample>>();
    auto latency = std::make_shared<std::vector<canvas::Sample>>();
    throughput->reserve(kTelemetrySamples);
    latency->reserve(kTelemetrySamples);
    for (std::size_t i = 0; i < kTelemetrySamples; ++i) {
        const double x = static_cast<double>(i);
        const double t = x * 0.0045;
        const double y1 = 54.0 + 20.0 * std::sin(t) + 7.0 * std::cos(t * 3.7);
        const double y2 = 38.0 + 16.0 * std::cos(t * 0.8) + 6.0 * std::sin(t * 5.3);
        throughput->push_back({x, y1});
        latency->push_back({x, y2});
    }
    return {
        {"Throughput", std::move(throughput), {42, 135, 240, 255}, canvas::ChartType::Area, 1.5f},
        {"Latency", std::move(latency), {36, 168, 112, 255}, canvas::ChartType::Line, 1.5f},
    };
}

void seedInitialNotes(store::Store& store) {
    store::Transaction tx;
    tx.put("note/01", "DockWorkspace: recursive splits + JSON round-trip");
    tx.put("note/02", "GridBox + ContainerQueryBox + 3-regime SpringSolver");
    tx.put("note/03", "Canvas2D gradients + 12k M4/LTTB ChartView + PDF 1.4");
    store.commit(tx);
}

std::string buildNetPreviewLine() {
    net::Request req;
    req.method = "GET";
    req.target = "/v1/telemetry";
    req.headers = {{"Accept", "application/json"}};
    const auto wire = net::detail::requestBytes(req, "localhost:8080", {}, 4096);
    const auto lineEnd = wire.find("\r\n");
    return lineEnd == std::string::npos ? wire : wire.substr(0, lineEnd);
}

struct PdfExportReport {
    bool requested{false};
    bool passed{false};
    std::size_t bytes{0};
    std::size_t vectorCommands{0};
    std::string error;
};

struct VectorCommandCounts {
    std::size_t fillRect{};
    std::size_t fillPath{};
    std::size_t strokePath{};
};

VectorCommandCounts countVectorCommands(const gfx::VectorRecording& rec) noexcept {
    VectorCommandCounts counts;
    for (const auto& cmd : rec.commands) {
        if (cmd.kind == gfx::VectorCmdKind::FillRect) ++counts.fillRect;
        else if (cmd.kind == gfx::VectorCmdKind::FillPath) ++counts.fillPath;
        else if (cmd.kind == gfx::VectorCmdKind::StrokePath) ++counts.strokePath;
    }
    return counts;
}

bool verifyPdfBytes(const std::vector<std::uint8_t>& data) noexcept {
    if (data.size() < 64) return false;
    const std::string_view view(reinterpret_cast<const char*>(data.data()), data.size());
    const bool hasHeader = view.starts_with("%PDF-1.4");
    const bool hasXref = view.find("xref\n") != std::string_view::npos;
    const bool hasShading = view.find("/Shading") != std::string_view::npos;
    const auto tail = view.substr(view.size() - std::min<std::size_t>(view.size(), 64));
    const bool hasEof = tail.find("%%EOF") != std::string_view::npos;
    return hasHeader && hasXref && hasShading && hasEof;
}

gfx::VectorRecording recordShowcaseVector(Widget& root, UiContext& ctx) {
    gfx::DrawList pdfDrawList;
    gfx::VectorRecording recording;
    recording.width = root.bounds.width > 0.f ? root.bounds.width : float(kWidth);
    recording.height = root.bounds.height > 0.f ? root.bounds.height : float(kHeight);
    recording.background = UiContext::rgba(ctx.theme.window);

    gfx::Painter painter(pdfDrawList);
    painter.setVectorSink(&recording);
    painter.setSpriteAtlas(&ctx.sprites.atlas);
    ctx.fill(painter, root.bounds, ctx.theme.window);
    root.paintTree(painter, ctx);
    return recording;
}

bool hasRequiredVectorKinds(const gfx::VectorRecording& recording) noexcept {
    const auto counts = countVectorCommands(recording);
    return counts.fillRect > 0 && counts.fillPath > 0 && counts.strokePath > 0;
}

PdfExportReport exportShowcasePdf(Widget& root, UiContext& ctx,
                                  const std::filesystem::path& outputPath) {
    PdfExportReport report;
    report.requested = true;

    const auto recording = recordShowcaseVector(root, ctx);
    report.vectorCommands = recording.commands.size();
    if (!hasRequiredVectorKinds(recording)) {
        report.error = "Missing recorded vector drawing commands";
        return report;
    }

    pdf::PdfOptions options;
    options.metadata.title = "Nuski Apex Showcase";
    options.metadata.author = "Nuski";
    options.metadata.subject = "Vector UI, Canvas2D, and Telemetry Export";
    pdf::PdfWriter writer(options);
    writer.addPage(recording);

    const auto bytes = writer.finalize();
    report.bytes = bytes.size();
    if (!verifyPdfBytes(bytes)) {
        report.error = "PDF 1.4 structural verification failed";
        return report;
    }

    const std::string_view payload(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (!core::AtomicFile::write(outputPath, payload, &report.error, true)) {
        return report;
    }
    report.passed = true;
    return report;
}

bool verifyStoreWalPersistence(const std::filesystem::path& walPath) {
    {
        store::Store writer(walPath);
        store::Transaction tx;
        tx.put("audit/key", "persisted-value");
        tx.putJson("audit/doc", Json::Object{{"ok", true}, {"count", std::int64_t{42}}});
        writer.commit(tx);
        writer.checkpoint();
    }
    store::Store reader(walPath);
    const auto snap = reader.snapshot();
    const auto val = snap.get("audit/key");
    const auto doc = snap.getJson("audit/doc");
    if (!val || *val != "persisted-value" || !doc) return false;
    const auto* obj = doc->getIf<Json::Object>();
    return obj && obj->contains("ok") && obj->contains("count");
}

bool verifyArabicPlurals() noexcept {
    using Cat = i18n::PluralCategory;
    if (!i18n::localeIsRtl("ar")) return false;
    if (i18n::pluralCardinal("ar", 0) != Cat::Zero) return false;
    if (i18n::pluralCardinal("ar", 2) != Cat::Two) return false;
    if (i18n::pluralCardinal("ar", 5) != Cat::Few) return false;
    return i18n::pluralCardinal("ar", 11) == Cat::Many;
}

bool verifyLtrPlurals(const i18n::MessageCatalog& catalog) {
    using Cat = i18n::PluralCategory;
    if (i18n::pluralCardinal("en", 1) != Cat::One) return false;
    if (i18n::pluralCardinal("en", i18n::DecimalOperand::parse("1.0")) != Cat::Other) return false;
    if (i18n::pluralCardinal("pl", 2) != Cat::Few) return false;
    if (i18n::pluralCardinal("pl", 5) != Cat::Many) return false;
    return i18n::pluralCardinal("ja", 1) == Cat::Other && catalog.hasKey("ja", "files");
}

bool verifyI18nCatalogRules(const i18n::MessageCatalog& catalog) {
    return verifyArabicPlurals() && verifyLtrPlurals(catalog);
}

bool allPassed(std::initializer_list<bool> checks) noexcept {
    for (bool ok : checks) {
        if (!ok) return false;
    }
    return true;
}

class ApexShowcase {
private:
    store::Store& store_;
    i18n::MessageCatalog catalog_;
    store::Store::Query<store::Entries> notesQuery_;
    Observable<std::string> springReadout_;
    Observable<std::string> flipStatus_;

public:
    OverlayStack root;
    devtools::DevToolsInspector* devtools_{};

    ApexShowcase(store::Store& store, EventLoop& loop)
        : store_(store),
          catalog_(makeShowcaseCatalog()),
          notesQuery_(store.watchPrefix("note/", loop)) {
        buildRoot();
        refreshSpringLabels();
        refreshI18nLabels();
    }

    void bind(UiContext& ctx) {
        ctx_ = &ctx;
        if (auto* anim = ctx.animator()) {
            flip_ = std::make_unique<FlipAnimator>(*anim, 26.0f, 1.0f);
            flip_->reducedMotion = ctx.reducedMotion;
        }
        devtools_->bindShortcut(ctx);
        bindToolbar(ctx);
        bindLayoutControls(ctx);
        bindI18nControls();
        bindCanvasControls(ctx);
        bindStoreControls();
    }

    void unbind() {
        flip_.reset();
        ctx_ = nullptr;
    }

    bool verifyDockRoundTrip() {
        if (!dock_) return false;
        const auto saved = dock_->saveLayoutJsonString(2);
        if (saved.find("\"split\"") == std::string::npos ||
            saved.find("\"tabs\"") == std::string::npos) {
            return false;
        }
        if (!dock_->restoreLayoutJson(saved)) return false;
        return dock_->saveLayoutJsonString(2) == saved && dock_->panelCount() == 5;
    }

    const i18n::MessageCatalog& catalog() const noexcept { return catalog_; }

private:
    void buildRoot() {
        root.semanticId = "apex";
        root.role = SemanticRole::Window;
        auto& shell = root.emplace<FlexBox>(Direction::Column, 8.f, 8.f);
        shell.semanticId = "apex/shell";
        buildToolbar(shell);
        buildDockWorkspace(shell);
        devtools_ = &root.emplace<devtools::DevToolsInspector>();
    }

    void buildToolbar(Widget& shell) {
        auto& bar = shell.emplace<FlexBox>(Direction::Row, 10.f);
        bar.semanticId = "apex/toolbar";
        bar.align = Align::Center;
        bar.flexShrink = 0.f;
        bar.preferred.height = 42.f;

        auto& title = bar.emplace<Label>("Nuski Apex", 18.f);
        title.semanticId = "apex/title";
        title.flexShrink = 0.f;

        auto& spacer = bar.emplace<Widget>(SemanticRole::Panel);
        spacer.flexGrow = 1.f;

        themeControl_ = &bar.emplace<SegmentedControl>(
            std::vector<std::string>{"Daylight", "Midnight", "Paper"}, 0);
        themeControl_->semanticId = "apex/theme";
        themeControl_->accessibleName = "Color theme";
        themeControl_->flexShrink = 0.f;

        rtlToggle_ = &bar.emplace<ToggleSwitch>("RTL", false);
        rtlToggle_->semanticId = "apex/rtl";
        rtlToggle_->accessibleName = "Right-to-left layout";
        rtlToggle_->flexShrink = 0.f;

        devtoolsBtn_ = &bar.emplace<Button>("DevTools", ButtonVariant::Tonal);
        devtoolsBtn_->semanticId = "apex/devtools_btn";
        devtoolsBtn_->tooltip = "Toggle F12 DevTools inspector";
        devtoolsBtn_->flexShrink = 0.f;
    }

    void buildDockWorkspace(Widget& shell) {
        dock_ = &shell.emplace<dock::DockWorkspace>();
        dock_->semanticId = "apex/dock";
        dock_->accessibleName = "Apex dock workspace";
        dock_->role = SemanticRole::Splitter;
        dock_->flexGrow = 1.f;

        dock_->addPanel("layout", "Layout & Motion", buildLayoutPanel(), {},
                        dock::DockZone::Center, false);
        dock_->registerPanel("canvas", "Canvas & Chart", buildCanvasPanel(), false);
        dock_->splitPanel("layout", "canvas", Direction::Row, 0.50f);
        dock_->registerPanel("i18n", "i18n & BiDi", buildI18nPanel(), false);
        dock_->splitPanel("layout", "i18n", Direction::Column, 0.52f);
        dock_->registerPanel("store", "Store & Live Query", buildStorePanel(), false);
        dock_->splitPanel("canvas", "store", Direction::Column, 0.56f);
        dock_->addPanel("net", "Net Codec", buildNetPanel(), "store",
                        dock::DockZone::Center, false);
        dock_->setActivePanel("store");
    }

    std::unique_ptr<Widget> buildContainerQueryDemo() {
        auto cq = std::make_unique<ContainerQueryBox>();
        cq->semanticId = "layout/container_query";
        cq->flexGrow = 1.f;

        auto compact = dsl::col(
            dsl::label("ContainerQuery: compact (<360px)", 13.f).id("layout/cq_compact_a"),
            dsl::label("Stacked breakpoint active", 12.f, true).id("layout/cq_compact_b")
        ).gap(2.f).id("layout/cq_compact").build();

        auto wide = dsl::row(
            dsl::label("ContainerQuery: wide (>=360px)", 13.f).id("layout/cq_wide_a"),
            dsl::label("DSL + FlipAnimator active", 12.f, true).id("layout/cq_wide_b")
        ).gap(12.f).align(Align::Center).id("layout/cq_wide").build();

        cq->addBreakpoint(0.f, std::move(compact), 0.f, "compact");
        cq->addBreakpoint(360.f, std::move(wide), 0.f, "wide");
        return cq;
    }

    std::unique_ptr<Widget> buildLayoutPanel() {
        auto regime = std::make_unique<SegmentedControl>(
            std::vector<std::string>{"Under", "Critical", "Over"}, 1);
        regime->semanticId = "layout/spring_regime";
        regime->accessibleName = "Spring damping regime";
        regime->flexShrink = 0.f;
        springRegime_ = regime.get();

        auto badgeCard = dsl::Builder<CardPanel>(std::make_unique<CardPanel>())
                             .id("layout/card_badge")
                             .area("badge")
                             .children(dsl::label("120px", 13.f).id("layout/badge_title"),
                                       dsl::label("fixed", 12.f, true).id("layout/badge_sub"));

        auto heroCard = dsl::Builder<CardPanel>(std::make_unique<CardPanel>())
                            .id("layout/card_hero")
                            .area("hero")
                            .children(dsl::label("1fr + minmax(150, 1fr)", 13.f).id("layout/hero_title"),
                                      dsl::label("", 12.f, true)
                                          .id("layout/spring_readout")
                                          .bind(springReadout_));

        auto sideCard = dsl::Builder<CardPanel>(std::make_unique<CardPanel>())
                            .id("layout/card_side")
                            .area("side")
                            .children(dsl::label("Named", 13.f).id("layout/side_title"),
                                      dsl::label("areas", 12.f, true).id("layout/side_sub"));

        auto mainCard = dsl::Builder<CardPanel>(std::make_unique<CardPanel>())
                            .id("layout/card_main")
                            .area("main")
                            .children(buildContainerQueryDemo());

        auto panel =
            dsl::col(
                dsl::row(
                    dsl::label("Grid, queries & springs", 14.f)
                        .id("layout/heading")
                        .grow(1.f),
                    std::move(regime),
                    dsl::button("Flip", ButtonVariant::Primary)
                        .id("layout/flip_btn")
                        .shrink(0.f)
                        .ref(flipBtn_))
                    .id("layout/header")
                    .gap(8.f)
                    .align(Align::Center)
                    .shrink(0.f),
                dsl::grid({GridTrack::fixed(120.f), GridTrack::fr(1.f),
                           GridTrack::minMax(150.f, 1.f, true)},
                          {GridTrack::fixed(68.f), GridTrack::fr(1.f)},
                          std::move(badgeCard), std::move(heroCard),
                          std::move(sideCard), std::move(mainCard))
                    .id("layout/grid")
                    .gap(8.f, 8.f)
                    .areas({"badge hero hero", "side main main"})
                    .grow(1.f)
                    .ref(grid_),
                dsl::label("", 12.f, true)
                    .id("layout/flip_status")
                    .shrink(0.f)
                    .bind(flipStatus_))
                .id("layout/panel")
                .padding(10.f)
                .gap(8.f)
                .build();
        return panel;
    }

    std::unique_ptr<Widget> buildI18nPanel() {
        auto panel = std::make_unique<FlexBox>(Direction::Column, 8.f, 10.f);
        panel->semanticId = "i18n/panel";

        auto& controls = panel->emplace<FlexBox>(Direction::Row, 8.f);
        controls.semanticId = "i18n/controls";
        controls.align = Align::Center;
        controls.flexShrink = 0.f;

        localeControl_ = &controls.emplace<SegmentedControl>(
            std::vector<std::string>{"EN", "AR", "PL", "JA"}, 0);
        localeControl_->semanticId = "i18n/locale";
        localeControl_->accessibleName = "Active locale";
        localeControl_->flexShrink = 0.f;

        decBtn_ = &controls.emplace<Button>("-1", ButtonVariant::Tonal);
        decBtn_->semanticId = "i18n/dec";
        decBtn_->flexShrink = 0.f;

        incBtn_ = &controls.emplace<Button>("+1", ButtonVariant::Tonal);
        incBtn_->semanticId = "i18n/inc";
        incBtn_->flexShrink = 0.f;

        cycleBtn_ = &controls.emplace<Button>("Cycle n", ButtonVariant::Primary);
        cycleBtn_->semanticId = "i18n/cycle";
        cycleBtn_->flexShrink = 0.f;

        auto& activeCard = panel->emplace<CardPanel>(Direction::Column, 4.f, 8.f);
        activeCard.semanticId = "i18n/active_card";
        activeCard.flexShrink = 0.f;
        i18nActiveTitle_ = &activeCard.emplace<Label>("", 14.f);
        i18nActiveTitle_->semanticId = "i18n/active_title";
        i18nActiveDetail_ = &activeCard.emplace<Label>("", 13.f, true);
        i18nActiveDetail_->semanticId = "i18n/active_detail";

        auto& matrixCard = panel->emplace<CardPanel>(Direction::Column, 4.f, 8.f);
        matrixCard.semanticId = "i18n/matrix_card";
        matrixCard.flexGrow = 1.f;
        for (std::size_t i = 0; i < kLocales.size(); ++i) {
            i18nLines_[i] = &matrixCard.emplace<Label>("", 13.f, i != 0);
            i18nLines_[i]->semanticId = std::string("i18n/line_") + kLocales[i].code;
        }
        return panel;
    }

    std::unique_ptr<Widget> buildCanvasPanel() {
        auto panel = std::make_unique<FlexBox>(Direction::Column, 8.f, 10.f);
        panel->semanticId = "canvas/panel";

        auto& top = panel->emplace<FlexBox>(Direction::Row, 8.f);
        top.semanticId = "canvas/controls";
        top.align = Align::Center;
        top.flexShrink = 0.f;

        auto& heading = top.emplace<Label>("Canvas2D + 12k ChartView", 14.f);
        heading.semanticId = "canvas/heading";
        heading.flexGrow = 1.f;

        downsampleControl_ = &top.emplace<SegmentedControl>(
            std::vector<std::string>{"M4", "LTTB"}, 0);
        downsampleControl_->semanticId = "canvas/downsample";
        downsampleControl_->accessibleName = "Chart downsampling algorithm";
        downsampleControl_->flexShrink = 0.f;

        pdfBtn_ = &top.emplace<Button>("PDF Check", ButtonVariant::Primary);
        pdfBtn_->semanticId = "canvas/pdf_btn";
        pdfBtn_->flexShrink = 0.f;

        auto& art = panel->emplace<canvas::CanvasWidget>();
        art.semanticId = "canvas/vector_art";
        art.accessibleName = "Vector paths and gradients";
        art.preferred = {580.f, 98.f};
        art.flexShrink = 0.f;
        auto* artPtr = &art;
        art.draw = [artPtr](canvas::Canvas2D& c) { paintApexVectorArt(c, artPtr->bounds); };

        chart_ = &panel->emplace<canvas::ChartView>();
        chart_->semanticId = "canvas/telemetry_chart";
        chart_->accessibleName = "Telemetry chart";
        chart_->preferred = {580.f, 180.f};
        chart_->flexGrow = 1.f;
        chart_->setSeries(makeTelemetrySeries());
        return panel;
    }

    std::unique_ptr<Widget> buildStorePanel() {
        auto panel = std::make_unique<FlexBox>(Direction::Column, 8.f, 10.f);
        panel->semanticId = "store/panel";

        auto& entryRow = panel->emplace<FlexBox>(Direction::Row, 8.f);
        entryRow.semanticId = "store/entry_row";
        entryRow.align = Align::Center;
        entryRow.flexShrink = 0.f;

        noteInput_ = &entryRow.emplace<LineEdit>("Verified Apex reactive WAL note");
        noteInput_->semanticId = "store/note_input";
        noteInput_->accessibleName = "New store note";
        noteInput_->flexGrow = 1.f;

        addNoteBtn_ = &entryRow.emplace<Button>("Add Note", ButtonVariant::Primary);
        addNoteBtn_->semanticId = "store/add_note";
        addNoteBtn_->flexShrink = 0.f;

        checkpointBtn_ = &entryRow.emplace<Button>("Checkpoint", ButtonVariant::Tonal);
        checkpointBtn_->semanticId = "store/checkpoint";
        checkpointBtn_->flexShrink = 0.f;

        storeStatus_ = &panel->emplace<Label>("WAL ready | reactive watchPrefix('note/')", 13.f, true);
        storeStatus_->semanticId = "store/status";
        storeStatus_->flexShrink = 0.f;

        auto& listCard = panel->emplace<CardPanel>(Direction::Column, 4.f, 8.f);
        listCard.semanticId = "store/notes_card";
        listCard.flexGrow = 1.f;
        auto& listTitle = listCard.emplace<Label>("Live Query Notes (store::Store)", 13.f);
        listTitle.semanticId = "store/notes_title";

        for (std::size_t i = 0; i < kNoteDisplayRows; ++i) {
            noteRows_[i] = &listCard.emplace<Label>("", 13.f, true);
            noteRows_[i]->semanticId = "store/note_row_" + std::to_string(i);
            noteRows_[i]->sensitiveData = true;
            noteRows_[i]->allowElide = true;
        }
        return panel;
    }

    std::unique_ptr<Widget> buildNetPanel() {
        auto panel = std::make_unique<FlexBox>(Direction::Column, 8.f, 10.f);
        panel->semanticId = "net/panel";
        auto& card = panel->emplace<CardPanel>(Direction::Column, 6.f, 10.f);
        card.semanticId = "net/card";
        card.flexGrow = 1.f;

        card.emplace<Label>("HTTP/1.1 & WebSocket Wire Codecs (Nuski::net)", 14.f).semanticId =
            "net/title";
        card.emplace<Label>("HTTP: " + buildNetPreviewLine(), 13.f, true).semanticId = "net/http";
        const auto accept = net::detail::acceptKey("dGhlIHNhbXBsZSBub25jZQ==");
        card.emplace<Label>("WS Accept: " + accept, 13.f, true).semanticId = "net/ws";
        return panel;
    }

    void bindToolbar(UiContext& ctx) {
        auto weak = WeakRef<UiContext>(ctx);
        themeControl_->keep(themeControl_->changed.connect(weak, [](UiContext& c, std::size_t idx) {
            const auto theme = idx == 1 ? Theme::Midnight : idx == 2 ? Theme::Paper : Theme::Daylight;
            c.theme = themeTokens(theme);
        }));
        rtlToggle_->keep(rtlToggle_->toggled.connect([this](bool rtl) { applyDirection(rtl); }));
        devtoolsBtn_->keep(devtoolsBtn_->clicked.connect([this] { devtools_->toggle(); }));
    }

    void bindLayoutControls(UiContext& ctx) {
        springRegime_->keep(springRegime_->changed.connect([this](std::size_t idx) {
            springIndex_ = idx;
            refreshSpringLabels();
        }));
        flipBtn_->keep(flipBtn_->clicked.connect(WeakRef<UiContext>(ctx), [this](UiContext& c) {
            triggerFlipTransition(c);
        }));
    }

    void bindI18nControls() {
        localeControl_->keep(localeControl_->changed.connect([this](std::size_t idx) {
            localeIndex_ = idx;
            const bool rtl = i18n::localeIsRtl(kLocales[localeIndex_].code);
            rtlToggle_->setChecked(rtl);
            applyDirection(rtl);
            refreshI18nLabels();
        }));
        decBtn_->keep(decBtn_->clicked.connect([this] {
            if (pluralCount_ > 0) --pluralCount_;
            refreshI18nLabels();
        }));
        incBtn_->keep(incBtn_->clicked.connect([this] {
            ++pluralCount_;
            refreshI18nLabels();
        }));
        cycleBtn_->keep(cycleBtn_->clicked.connect([this] {
            sampleCursor_ = (sampleCursor_ + 1) % kSampleCounts.size();
            pluralCount_ = kSampleCounts[sampleCursor_];
            refreshI18nLabels();
        }));
    }

    void bindCanvasControls(UiContext& ctx) {
        downsampleControl_->keep(downsampleControl_->changed.connect([this](std::size_t idx) {
            chart_->setDownsampling(idx == 0 ? canvas::Downsampling::M4
                                             : canvas::Downsampling::LTTB);
        }));
        pdfBtn_->keep(pdfBtn_->clicked.connect(WeakRef<UiContext>(ctx), [this](UiContext& c) {
            gfx::DrawList scratch;
            gfx::VectorRecording rec;
            rec.width = root.bounds.width;
            rec.height = root.bounds.height;
            gfx::Painter p(scratch);
            p.setVectorSink(&rec);
            root.paintTree(p, c);
            storeStatus_->accessibleName =
                "VectorSink recorded " + std::to_string(rec.commands.size()) + " commands";
        }));
    }

    void bindStoreControls() {
        addNoteBtn_->keep(addNoteBtn_->clicked.connect([this] { commitInputNote(); }));
        checkpointBtn_->keep(checkpointBtn_->clicked.connect([this] {
            store_.checkpoint();
            storeStatus_->accessibleName = "WAL checkpoint committed durably";
        }));
        storeStatus_->keep(bindObservable(
            *notesQuery_, WeakRef<Label>(*storeStatus_),
            [this](Label& status, const store::Entries& entries) {
                updateNoteRows(status, entries);
            }));
    }

    void commitInputNote() {
        const auto text = noteInput_->text();
        if (text.empty()) return;
        store::Transaction tx;
        char keyBuf[32];
        std::snprintf(keyBuf, sizeof(keyBuf), "note/%02u", ++noteSeq_);
        tx.put(keyBuf, text);
        store_.commit(tx);
    }

    void updateNoteRows(Label& status, const store::Entries& entries) {
        status.accessibleName =
            "WAL active | " + std::to_string(entries.size()) + " notes | watchPrefix('note/')";
        const std::size_t start = entries.size() > kNoteDisplayRows
                                      ? entries.size() - kNoteDisplayRows
                                      : 0;
        for (std::size_t i = 0; i < kNoteDisplayRows; ++i) {
            const std::size_t idx = start + i;
            noteRows_[i]->accessibleName =
                idx < entries.size() ? (entries[idx].key + ": " + entries[idx].value) : "";
        }
    }

    void applyDirection(bool rtl) {
        const auto dir = rtl ? LayoutDirection::Rtl : LayoutDirection::Ltr;
        root.layoutDirection = dir;
        if (ctx_) ctx_->baseDirection = dir;
        refreshI18nLabels();
    }

    void triggerFlipTransition(UiContext& ctx) {
        const auto& preset = kSpringPresets[std::min(springIndex_, kSpringPresets.size() - 1)];
        if (flip_) {
            flip_->omega = preset.omega;
            flip_->dampingRatio = preset.damping;
            flip_->reducedMotion = ctx.reducedMotion;
            flip_->captureChildren(*grid_);
        }
        flippedGrid_ = !flippedGrid_;
        grid_->setAreas(flippedGrid_ ? std::vector<std::string>{"hero hero badge", "main main side"}
                                     : std::vector<std::string>{"badge hero hero", "side main main"});
        if (!grid_->bounds.empty()) grid_->arrange(grid_->bounds);
        if (flip_) flip_->play();
        flipStatus_.set(std::string("Spring: ") + preset.name +
                        (flippedGrid_ ? " | FLIP: mirrored" : " | FLIP: default"));
    }

    void refreshSpringLabels() {
        springReadout_.set(summarizeSpring(springIndex_));
        const auto& preset = kSpringPresets[std::min(springIndex_, kSpringPresets.size() - 1)];
        flipStatus_.set(std::string("Spring regimes: Under(0.45) / Critical(1.0) / Over(1.8) | Active: ") +
                        preset.name);
    }

    void refreshI18nLabels() {
        const auto& loc = kLocales[std::min(localeIndex_, kLocales.size() - 1)];
        const auto cat = i18n::pluralCardinal(loc.code, pluralCount_);
        const bool rtl = root.layoutDirection == LayoutDirection::Rtl;
        i18nActiveTitle_->accessibleName =
            std::string("Active: ") + loc.label + " [" +
            std::string(i18n::pluralCategoryName(cat)) + "] | Dir: " + (rtl ? "RTL" : "LTR");
        const auto decCat = i18n::pluralCardinal(loc.code, i18n::DecimalOperand::parse("1.0"));
        i18nActiveDetail_->accessibleName =
            "n=" + std::to_string(pluralCount_) + " -> " +
            catalog_.formatPlural(loc.code, "files", pluralCount_) + " | 1.0 -> " +
            std::string(i18n::pluralCategoryName(decCat));
        for (std::size_t i = 0; i < kLocales.size(); ++i) {
            i18nLines_[i]->accessibleName = formatLocaleSummary(catalog_, kLocales[i].code, pluralCount_);
        }
    }

    UiContext* ctx_{};
    SegmentedControl* themeControl_{};
    ToggleSwitch* rtlToggle_{};
    Button* devtoolsBtn_{};
    dock::DockWorkspace* dock_{};
    GridBox* grid_{};
    SegmentedControl* springRegime_{};
    Button* flipBtn_{};
    SegmentedControl* localeControl_{};
    Button* decBtn_{};
    Button* incBtn_{};
    Button* cycleBtn_{};
    Label* i18nActiveTitle_{};
    Label* i18nActiveDetail_{};
    std::array<Label*, 4> i18nLines_{};
    SegmentedControl* downsampleControl_{};
    Button* pdfBtn_{};
    canvas::ChartView* chart_{};
    LineEdit* noteInput_{};
    Button* addNoteBtn_{};
    Button* checkpointBtn_{};
    Label* storeStatus_{};
    std::array<Label*, kNoteDisplayRows> noteRows_{};

    std::size_t springIndex_{1};
    std::size_t localeIndex_{0};
    std::size_t sampleCursor_{2};
    std::int64_t pluralCount_{2};
    unsigned noteSeq_{3};
    bool flippedGrid_{false};
    std::unique_ptr<FlipAnimator> flip_;
};

std::optional<gfx::FontFace> loadFont(bool headless) {
    if (headless) {
        if (auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT)) return font;
    }
    if (auto font = gfx::defaultSystemFont()) {
        return gfx::FontFace::loadFile(font->path, font->face_index);
    }
    return {};
}

Json pdfReportToJson(const PdfExportReport& report) {
    return Json::Object{
        {"requested", report.requested},
        {"passed", report.passed},
        {"bytes", static_cast<std::int64_t>(report.bytes)},
        {"vectorCommands", static_cast<std::int64_t>(report.vectorCommands)},
        {"error", report.error},
    };
}

int runHeadlessAudit(ApexShowcase& app, agent::AgentBridge& bridge,
                     const ScopedTempDir& tempDir, bool settled,
                     const PdfExportReport& pdfReport) {
    const auto activeReport = bridge.audit();
    const auto passiveReport = bridge.auditPassive();
    const bool dockOk = app.verifyDockRoundTrip();
    const bool walOk = verifyStoreWalPersistence(tempDir.path() / "wal_verify.wal");
    const bool i18nOk = verifyI18nCatalogRules(app.catalog());
    const bool pdfOk = !pdfReport.requested || pdfReport.passed;
    const bool passed = allPassed(
        {settled, activeReport.passed, passiveReport.passed, dockOk, walOk, i18nOk, pdfOk});

    Json::Object summary{
        {"passed", passed},
        {"settled", settled},
        {"activeAudit", activeReport.toJson()},
        {"passiveAudit", passiveReport.toJson()},
        {"dockRoundTrip", dockOk},
        {"storeWalPersistence", walOk},
        {"i18nPlurals", i18nOk},
        {"pdfExport", pdfReportToJson(pdfReport)},
    };
    std::cout << Json(std::move(summary)).serialize() << std::endl;
    return passed ? 0 : 1;
}

std::optional<std::filesystem::path> prepareArtifactRoot(const CliResult& args,
                                                         const ScopedTempDir& tempDir) {
    const auto configured = args.value("artifact-root");
    if (configured && configured->empty()) {
        std::cerr << "Artifact root must not be empty; omit --artifact-root to use a private temporary directory\n";
        return std::nullopt;
    }
    auto root = configured ? std::filesystem::path(std::string(*configured))
                           : tempDir.path() / "artifacts";
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec) {
        std::cerr << "Unable to create artifact root: " << ec.message() << '\n';
        return std::nullopt;
    }
    if (!configured) {
        std::filesystem::permissions(root, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace, ec);
        if (ec) {
            std::cerr << "Unable to secure artifact root: " << ec.message() << '\n';
            return std::nullopt;
        }
    }
    return root;
}

bool configureArtifactRoot(agent::AgentBridge& bridge, const CliResult& args,
                           const ScopedTempDir& tempDir) {
    const auto root = prepareArtifactRoot(args, tempDir);
    if (!root) return false;
    bridge.setArtifactRoot(*root);
    return true;
}

int runAgentStdio(agent::AgentBridge& bridge, ApexShowcase& app, bool settled) {
    if (!settled) std::cerr << "Initial agent frame did not settle\n";
    else bridge.serveStdio(std::cin, std::cout);
    app.unbind();
    return settled ? 0 : 1;
}

int runReplayTrace(agent::AgentBridge& bridge, ApexShowcase& app, std::string_view tracePath) {
    const auto report = agent::replayTraceFile(bridge, std::filesystem::path(std::string(tracePath)));
    std::cout << report.toJson().serialize() << std::endl;
    app.unbind();
    return report.passed ? 0 : 1;
}

int runBatchReports(ApexShowcase& app, UiContext& ctx, agent::AgentBridge& bridge,
                    const ScopedTempDir& tempDir, const CliResult& args, bool settled) {
    PdfExportReport pdfReport;
    if (auto pdfPath = args.value("export-pdf")) {
        pdfReport = exportShowcasePdf(app.root, ctx, std::filesystem::path(*pdfPath));
    }

    if (args.has("headless-audit")) return runHeadlessAudit(app, bridge, tempDir, settled, pdfReport);
    std::cout << Json(Json::Object{{"pdfExport", pdfReportToJson(pdfReport)}}).serialize() << std::endl;
    return (settled && pdfReport.passed) ? 0 : 1;
}

int runBatch(gfx::FontFace face, const CliResult& args) {
    ScopedTempDir tempDir;
    HeadlessEventLoop loop;
    store::Store store(tempDir.path() / "apex.wal");
    seedInitialNotes(store);

    UiContext ctx(std::move(face), themeTokens(), &loop);
    ctx.reducedMotion = true;
    ApexShowcase app(store, loop);
    app.bind(ctx);

    agent::AgentBridge bridge(app.root, ctx, kWidth, kHeight);
    const auto tracePath = args.value("replay-trace");
    const bool agentMode = args.has("agent-stdio") || tracePath.has_value();
    if (agentMode && !configureArtifactRoot(bridge, args, tempDir)) {
        app.unbind();
        return 1;
    }
    const bool settled = bridge.settle();

    if (args.has("agent-stdio")) return runAgentStdio(bridge, app, settled);
    if (tracePath) return runReplayTrace(bridge, app, *tracePath);

    const int exitCode = runBatchReports(app, ctx, bridge, tempDir, args, settled);
    app.unbind();
    return exitCode;
}

void paintNativeFrame(ApexShowcase& app, UiContext& ctx, gfx::DrawList& frame) {
    if (!ctx.window || !ctx.presenter) return;
    auto& w = *ctx.window;
    if (!ctx.presenter->resize(w.physicalWidth(), w.physicalHeight(), w.scale())) return;
    const auto t0 = std::chrono::steady_clock::now();
    ctx.RenderFrame(app.root, frame, float(w.logicalWidth()), float(w.logicalHeight()), w.scale());
    const auto t1 = std::chrono::steady_clock::now();
    ctx.presenter->present(frame, ctx.glyphs.atlas, ctx.sprites.atlas, ctx.rgba(ctx.theme.window));
    const auto t2 = std::chrono::steady_clock::now();
    const double paintUs =
        std::chrono::duration<double, std::micro>(t1 - t0).count();
    const double presentUs =
        std::chrono::duration<double, std::micro>(t2 - t1).count();
    app.devtools_->recordFrameSample({paintUs * 0.35, paintUs * 0.65, presentUs,
                                      static_cast<std::uint32_t>(frame.prims().size()),
                                      ctx.retainedHits, 0});
}

bool dispatchA11yAction(ApexShowcase& app, UiContext& ctx, const ui::SemanticActionRequest& req) {
    const bool ok = ctx.dispatchSemanticAction(app.root, req);
    if (ok && ctx.window) ctx.window->requestFrame();
    return ok;
}

void dispatchNativeEvent(const window::InputEvent& event, window::WindowManager& wm,
                         window::WindowHandle handle,
                         std::unique_ptr<gpu::HybridPresenter>& presenter, ApexShowcase& app,
                         UiContext& ctx, gfx::DrawList& frame) {
    if (std::holds_alternative<window::CloseEvent>(event)) {
        ctx.window = nullptr;
        ctx.presenter = nullptr;
        presenter.reset();
        wm.close(handle);
    } else if (std::holds_alternative<window::PaintEvent>(event)) {
        paintNativeFrame(app, ctx, frame);
    } else if (std::holds_alternative<window::ResizeEvent>(event)) {
        if (ctx.window) ctx.window->requestFrame();
    } else {
        ctx.dispatch(app.root, event);
    }
}

std::unique_ptr<agent::LiveAgentSession> startLiveAgentSession(
    EventLoop& loop, ApexShowcase& app, UiContext& ctx, window::Window* win,
    const CliResult& args, const ScopedTempDir& tempDir, bool& ok) {
    ok = true;
    const auto customPath = args.value("agent-socket-path");
    if (!args.has("agent-socket") && !customPath) return {};
    if (customPath && customPath->empty()) {
        std::cerr << "Agent socket path must not be empty\n";
        ok = false;
        return {};
    }
    const auto artifactRoot = prepareArtifactRoot(args, tempDir);
    if (!artifactRoot) {
        ok = false;
        return {};
    }
    agent::LiveSessionOptions opts;
    opts.socketPath = customPath ? std::filesystem::path(std::string(*customPath))
                                 : agent::defaultAgentSocketPath("apex");
    opts.artifactRoot = *artifactRoot;
    auto session = std::make_unique<agent::LiveAgentSession>(loop, app.root, ctx, win, std::move(opts));
    std::string err;
    if (!session->start(&err)) {
        std::cerr << "Unable to start live agent session: " << err << '\n';
        ok = false;
        return {};
    }
    std::cerr << "Live agent socket listening at " << session->socketPath().string() << '\n';
    return session;
}

int runNative(gfx::FontFace face, const CliResult& args) {
    ScopedTempDir tempDir;
    EventLoop loop;
    window::WindowManager wm(loop);
    wm.quitOnLastWindowClosed(true);

    window::WindowConfig config;
    config.title = "Nuski Apex Showcase";
    config.appId = "nuski_gallery_apex";
    config.width = kWidth;
    config.height = kHeight;
    config.minWidth = 960;
    config.minHeight = 640;
    config.renderer = window::RendererPolicy::GpuFirst;

    const auto handle = wm.createNative(config);
    auto* win = wm.get(handle);
    if (!win) return 1;
    auto presenter = gpu::createPresenter(win->surfaceHandle(), config.renderer, win);

    store::Store store(tempDir.path() / "apex.wal");
    seedInitialNotes(store);

    UiContext ctx(std::move(face), themeTokens(), &loop);
    ctx.window = win;
    ctx.presenter = presenter.get();

    ApexShowcase app(store, loop);
    app.bind(ctx);

    a11y::PlatformA11y a11yBridge(
        loop,
        [&](const ui::SemanticActionRequest& req) { return dispatchA11yAction(app, ctx, req); },
        win->surfaceHandle().surface);
    ctx.addSemanticSnapshotObserver(&a11yBridge);

    gfx::DrawList frame;
    win->setEventCallback([&](const window::InputEvent& event) {
        dispatchNativeEvent(event, wm, handle, presenter, app, ctx, frame);
    });
    win->setPlatformEventCallback([&](const window::PlatformEvent& e) {
        ctx.dispatch(app.root, e);
    });

    bool liveOk = true;
    auto liveSession = startLiveAgentSession(loop, app, ctx, win, args, tempDir, liveOk);
    if (!liveOk) {
        ctx.removeSemanticSnapshotObserver(&a11yBridge);
        app.unbind();
        ctx.window = nullptr;
        ctx.presenter = nullptr;
        return 1;
    }

    win->show();
    loop.run();

    if (liveSession) liveSession->stop();
    if (auto* live = wm.get(handle)) {
        live->setPlatformEventCallback({});
        live->setEventCallback({});
    }
    ctx.removeSemanticSnapshotObserver(&a11yBridge);
    app.unbind();
    ctx.window = nullptr;
    ctx.presenter = nullptr;
    return 0;
}

int printUsage(bool help) {
    auto& out = help ? std::cout : std::cerr;
    out << "nuski_gallery_apex [--headless-audit] [--export-pdf PATH] "
           "[--agent-stdio] [--agent-socket] [--agent-socket-path PATH] "
           "[--artifact-root DIR] [--replay-trace PATH] [--help] [--version]\n";
    return help ? 0 : 2;
}

int runApp(const CliResult& args) {
    const bool batch = args.has("headless-audit") || args.has("export-pdf") ||
                       args.has("agent-stdio") || args.has("replay-trace");
    auto font = loadFont(batch);
    if (!font) {
        std::cerr << "No usable font found\n";
        return 1;
    }
    return batch ? runBatch(std::move(*font), args) : runNative(std::move(*font), args);
}

} // namespace

int main(int argc, char** argv) {
    nuski::CliParser parser;
    parser.addFlag("headless-audit");
    parser.addFlag("agent-stdio");
    parser.addFlag("agent-socket");
    parser.addOption("agent-socket-path");
    parser.addOption("export-pdf");
    parser.addOption("artifact-root");
    parser.addOption("replay-trace");
    const auto args = parser.parse(argc, argv);
    if (!args || !args.positionals.empty() || args.helpRequested()) {
        return printUsage(args.helpRequested());
    }
    if (args.versionRequested()) {
        std::cout << "Nuski Apex " NUSKI_VERSION_STRING "\n";
        return 0;
    }
    return runApp(args);
}
