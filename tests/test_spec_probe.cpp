// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/audits.h>
#include <nuski/core/reactive.h>
#include <nuski/core/theme.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/layout.h>

#include <cmath>
#include <concepts>
#include <cstdint>
#include <functional>
#include <iostream>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

using namespace nuski;
using namespace nuski::ui;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) {
        throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
    }
}

bool near(float a, float b, float eps = 0.05f) {
    return std::abs(a - b) <= eps;
}

// Compile-time public API contract assertions for high-value symbols, fields,
// signals, and C++20 DSL concepts.
static_assert(std::same_as<decltype(&GridTrack::minMax), GridTrack (*)(float, float, bool)>);
static_assert(std::same_as<decltype(&themeTokens), ThemeTokens (*)(Theme) noexcept>);
using PassiveAuditFn =
    agent::AuditReport (*)(const gfx::DrawList&, const SemanticSnapshot&,
                           std::span<const std::uint8_t>, unsigned, unsigned, const UiContext*);
using PassiveAuditOptsFn =
    agent::AuditReport (*)(const gfx::DrawList&, const SemanticSnapshot&,
                           std::span<const std::uint8_t>, unsigned, unsigned, const UiContext*,
                           const agent::AuditOptions&);
using ActiveAuditFn = agent::AuditReport (*)(Widget&, UiContext&, const gfx::DrawList&);
using ActiveAuditOptsFn =
    agent::AuditReport (*)(Widget&, UiContext&, const gfx::DrawList&, const agent::AuditOptions&);
[[maybe_unused]] constexpr PassiveAuditFn kPassiveAudit = &agent::auditPassive;
[[maybe_unused]] constexpr PassiveAuditOptsFn kPassiveAuditOpts = &agent::auditPassive;
[[maybe_unused]] constexpr ActiveAuditFn kActiveAudit = &agent::runAudits;
[[maybe_unused]] constexpr ActiveAuditOptsFn kActiveAuditOpts = &agent::runAudits;
static_assert(std::same_as<decltype(kPassiveAudit), const PassiveAuditFn>);
static_assert(std::same_as<decltype(kPassiveAuditOpts), const PassiveAuditOptsFn>);
static_assert(std::same_as<decltype(kActiveAudit), const ActiveAuditFn>);
static_assert(std::same_as<decltype(kActiveAuditOpts), const ActiveAuditOptsFn>);

static_assert(std::same_as<decltype(std::declval<Widget&>().semanticId), Widget::SemanticId>);
static_assert(std::same_as<decltype(std::declval<Label&>().accessibleName), std::string>);
static_assert(std::same_as<decltype(&FlexBox::gap), float FlexBox::*>);
static_assert(std::same_as<decltype(&FlexBox::padding), float FlexBox::*>);
static_assert(std::same_as<decltype(&ContainerQueryBox::onBreakpoint),
                           std::function<void(float, float)> ContainerQueryBox::*>);

static_assert(std::same_as<decltype(&Button::clicked), Signal<> Button::*>);
static_assert(std::same_as<decltype(&ToggleSwitch::toggled), Signal<bool> ToggleSwitch::*>);
static_assert(std::same_as<decltype(std::declval<CheckBox&>().toggled), Signal<bool>>);
static_assert(std::same_as<decltype(&LineEdit::changed), Signal<std::string> LineEdit::*>);
static_assert(std::same_as<decltype(&Slider::valueChanged), Signal<float> Slider::*>);

static_assert(dsl::BindableReadOnly<Label, std::string>);
static_assert(dsl::BindableReadOnly<Label, int>);
static_assert(dsl::BindableReadOnly<Button, std::string>);
static_assert(dsl::BindableReadOnly<CheckBox, bool>);
static_assert(dsl::BindableReadOnly<ToggleSwitch, bool>);
static_assert(dsl::BindableReadOnly<LineEdit, std::string>);
static_assert(dsl::BindableReadOnly<Slider, float>);
static_assert(!dsl::BindableReadOnly<FlexBox, std::string>);
static_assert(!dsl::BindableReadOnly<CheckBox, std::string>);
static_assert(!dsl::BindableReadOnly<Slider, int>);

static_assert(dsl::BindableTwoWay<CheckBox, bool>);
static_assert(dsl::BindableTwoWay<ToggleSwitch, bool>);
static_assert(dsl::BindableTwoWay<LineEdit, std::string>);
static_assert(dsl::BindableTwoWay<Slider, float>);
static_assert(!dsl::BindableTwoWay<Label, std::string>);
static_assert(!dsl::BindableTwoWay<Button, std::string>);
static_assert(!dsl::BindableTwoWay<FlexBox, bool>);

struct ProbeItem {
    std::string key;
    std::string title;
    bool operator==(const ProbeItem&) const = default;
};

struct ProbeScene {
    gfx::DrawList list;
    UiContext ctx;
    OverlayStack root;

    explicit ProbeScene(gfx::FontFace face) : ctx(std::move(face), themeTokens(Theme::Daylight)) {
        root.role = SemanticRole::Window;
        root.semanticId = "probe/window";
    }

    void render(float w = 640.f, float h = 480.f) { ctx.RenderFrame(root, list, w, h, 1.f); }

    void click(const Widget& w) {
        const auto b = w.bounds;
        const float cx = b.x + b.width * 0.5f;
        const float cy = b.y + b.height * 0.5f;
        ctx.dispatch(root, PointerButtonEvent{cx, cy, MouseButton::Left, true});
        ctx.dispatch(root, PointerButtonEvent{cx, cy, MouseButton::Left, false});
    }
};

void checkPassiveAndActiveAudits(ProbeScene& scene, unsigned w, unsigned h) {
    scene.render(float(w), float(h));
    auto snapshot = scene.ctx.semanticSnapshot();
    check(snapshot != nullptr);
    check(!snapshot->nodes.empty());

    gfx::SoftwareBackend fb;
    check(fb.resize(w, h, gfx::FramebufferFormat::RGBA8));
    fb.render(scene.list, scene.ctx.glyphs.atlas, scene.ctx.sprites.atlas,
              UiContext::rgba(scene.ctx.theme.window));

    const auto passiveWithCtx =
        agent::auditPassive(scene.list, *snapshot, fb.pixels(), w, h, &scene.ctx);
    check(passiveWithCtx.passed);
    const auto passivePixelsOnly = agent::auditPassive(scene.list, *snapshot, fb.pixels(), w, h);
    check(passivePixelsOnly.passed);
    const auto activeReport = agent::runAudits(scene.root, scene.ctx, scene.list);
    check(activeReport.passed);
}

void testCanonicalDslRecipeAndAudits(gfx::FontFace face) {
    ProbeScene scene(face);
    Observable<bool> syncEnabled(false);
    Observable<std::string> query("alpha");
    Observable<float> gain(0.25f);
    Observable<std::vector<ProbeItem>> items({{"a", "Alpha"}, {"b", "Beta"}});
    auto summary = makeComputed(
        [&] { return std::string(syncEnabled.get() ? "Sync: On" : "Sync: Off"); }, syncEnabled);

    int runClicks = 0;
    int checkChanges = 0;
    Label* titleLbl = nullptr;
    Button* runBtn = nullptr;
    CheckBox* syncCheck = nullptr;
    ToggleSwitch* mirrorToggle = nullptr;
    LineEdit* queryEdit = nullptr;
    Slider* gainSlider = nullptr;
    FlexBox* rootCol = nullptr;
    FlexBox* listBox = nullptr;

    scene.root.add(
        dsl::col(
            dsl::row(
                dsl::label().id("probe/title").ref(titleLbl).bind(summary),
                dsl::spacer(),
                dsl::button("Run", ButtonVariant::Primary)
                    .id("probe/run")
                    .ref(runBtn)
                    .onClick([&] { ++runClicks; }))
                .id("probe/header")
                .gap(12.f),
            dsl::panel(
                dsl::row(
                    dsl::checkbox("Auto sync")
                        .id("probe/auto_sync")
                        .ref(syncCheck)
                        .bind(syncEnabled)
                        .onChange([&](bool) { ++checkChanges; }),
                    dsl::toggle("Mirror")
                        .id("probe/mirror")
                        .ref(mirrorToggle)
                        .bind(syncEnabled))
                    .id("probe/toggles")
                    .gap(12.f),
                dsl::grid({GridTrack::minMax(220.f, 1.f, true), GridTrack::fr(1.f)},
                          dsl::input()
                              .id("probe/query")
                              .placeholder("Filter")
                              .size(220.f, 34.f)
                              .ref(queryEdit)
                              .bind(query),
                          dsl::slider(0.f, 1.f, 0.25f)
                              .id("probe/gain")
                              .size(220.f, 28.f)
                              .ref(gainSlider)
                              .bind(gain))
                    .id("probe/grid")
                    .gap(12.f))
                .id("probe/panel")
                .gap(10.f)
                .padding(12.f),
            dsl::when(true, dsl::label("Ready").id("probe/ready")),
            dsl::when(false, [] { return dsl::label("Skipped").id("probe/skipped"); }),
            dsl::forEach(
                items,
                [](const ProbeItem& item) { return item.key; },
                [](const ProbeItem& item) {
                    return dsl::label(item.title).id("probe/item/" + item.key);
                },
                [](Label& lbl, const ProbeItem& item) { lbl.accessibleName = item.title; })
                .id("probe/items")
                .gap(6.f)
                .ref(listBox))
            .id("probe/root")
            .gap(12.f)
            .padding(16.f)
            .ref(rootCol));

    check(near(rootCol->gap, 12.f));
    check(near(rootCol->padding, 16.f));
    check(scene.root.find("probe/ready") != nullptr);
    check(scene.root.find("probe/skipped") == nullptr);
    check(titleLbl->accessibleName == "Sync: Off");

    checkPassiveAndActiveAudits(scene, 640, 480);

    // CheckBox two-way binding + CheckBox::toggled + Button::clicked + LineEdit + Slider.
    scene.click(*syncCheck);
    check(syncEnabled.get());
    check(syncCheck->states.checked);
    check(mirrorToggle->states.checked);
    check(titleLbl->accessibleName == "Sync: On");
    check(checkChanges == 1);

    syncEnabled.set(false);
    check(!syncCheck->states.checked);
    check(!mirrorToggle->states.checked);

    scene.click(*runBtn);
    check(runClicks == 1);

    queryEdit->setText("beta");
    check(query.get() == "beta");
    gainSlider->setValue(0.75f);
    check(near(gain.get(), 0.75f));

    items.set({{"b", "Beta2"}, {"a", "Alpha2"}});
    check(listBox->children().size() == 2);
    check(listBox->children()[0]->accessibleName == "Beta2");
    check(listBox->children()[1]->accessibleName == "Alpha2");
}

void testContainerQueryAndDirectReactive(gfx::FontFace face) {
    ProbeScene scene(face);
    auto& cq = scene.root.emplace<ContainerQueryBox>();
    int bpHits = 0;
    cq.onBreakpoint = [&](float, float) { ++bpHits; };
    auto& narrow = cq.addBreakpoint(0.f, std::make_unique<Label>("Narrow"), 0.f, "narrow");
    auto& wide = cq.addBreakpoint(500.f, std::make_unique<Label>("Wide"), 0.f, "wide");

    Observable<int> counter(1);
    auto doubled = makeComputed([&] { return counter.get() * 2; }, counter);
    narrow.keep(bindObservable(doubled, WeakRef<Widget>(narrow), [](Widget& w, int value) {
        w.accessibleName = "Count " + std::to_string(value);
    }));
    check(narrow.accessibleName == "Count 2");
    counter.set(4);
    check(narrow.accessibleName == "Count 8");

    scene.render(320.f, 200.f);
    check(bpHits == 1);
    check(narrow.visible);
    check(!wide.visible);

    scene.render(600.f, 200.f);
    check(bpHits == 2);
    check(!narrow.visible);
    check(wide.visible);
}

} // namespace

int main() {
    try {
        auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        testCanonicalDslRecipeAndAudits(*face);
        testContainerQueryAndDirectReactive(*face);
    } catch (const std::exception& e) {
        std::cerr << "test_spec_probe failed at " << e.what() << '\n';
        return 1;
    }
    return 0;
}
