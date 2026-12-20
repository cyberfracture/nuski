// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/audits.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/layout.h>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace nuski;
using namespace nuski::agent;
using namespace nuski::ui;
using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;

#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        if (!(expr)) throw std::runtime_error(std::string(#expr) + " at " + std::to_string(__LINE__)); \
    } while (false)

template<class T>
const T& as(const Json& value) {
    auto* data = value.getIf<T>();
    if (!data) throw std::runtime_error("Unexpected JSON type in " + value.serialize());
    return *data;
}

const Json& get(const Json& value, const char* key) {
    return as<Object>(value).at(key);
}

bool sameThemeSnapshot(const ThemeTokens& a, const ThemeTokens& b) {
    return a.window == b.window && a.text == b.text && a.accent == b.accent &&
           a.scrollbar == b.scrollbar;
}

class FixedHeightHost : public Widget {
public:
    SizeF measure(float width, float) override { return {width, 40.f}; }

    void arrange(RectF box) override {
        setBounds(box);
        for (auto& child : children()) child->arrange({box.x, box.y, box.width, 40.f});
    }
};

class ThrowingPaint : public Widget {
public:
    struct PaintFailure {};
    void paint(Painter&, UiContext&) override { throw PaintFailure{}; }
};

struct ResponsiveFixture {
    ResponsiveFixture() {
        root.semanticId = "responsive/root";
        auto& row = root.emplace<FlexBox>(Direction::Row, 342.f, 0.f);
        row.semanticId = "responsive/row";
        row.align = Align::Start;
        auto& first = row.emplace<Button>();
        first.semanticId = "responsive/first";
        first.preferred = {19.f, 34.f};
        first.minSize = {19.f, 34.f};
        first.flexShrink = 0.f;
        auto& second = row.emplace<Button>();
        second.semanticId = "responsive/second";
        second.preferred = {19.f, 34.f};
        second.minSize = {19.f, 34.f};
        second.flexShrink = 0.f;
    }

    FixedHeightHost root;
};

SweepConfig fixtureConfig() {
    SweepConfig config;
    config.height = 120;
    config.auditOptions.minTargetSizePx = 0.0;
    return config;
}

void responsiveBreakpointAndStateRestore(gfx::FontFace font) {
    UiContext context(font, themeTokens(Theme::Midnight));
    const auto originalTheme = context.theme;
    context.baseDirection = LayoutDirection::Rtl;
    context.scale = 1.25f;
    context.glyphs.missingGlyphs = 7;
    ResponsiveFixture fixture;

    auto config = fixtureConfig();
    config.widths = {640, 360};
    const auto report = runAuditSweep(fixture.root, context, config);

    CHECK(!report.passed);
    CHECK(report.configsEvaluated == 2);
    CHECK(!report.truncated);
    CHECK(report.failures.size() == 1);
    const auto& failure = report.failures.front();
    CHECK(failure.width == 360);
    CHECK(failure.breakingWidth.has_value());
    CHECK(*failure.breakingWidth == 379);
    CHECK(failure.culprit.has_value());
    CHECK(failure.culprit->audit == "UnintendedClipping");
    CHECK(failure.culprit->semanticId == "responsive/second");
    CHECK(sameThemeSnapshot(context.theme, originalTheme));
    CHECK(context.baseDirection == LayoutDirection::Rtl);
    CHECK(context.scale == 1.25f);
    CHECK(context.glyphs.missingGlyphs == 7);

    const auto json = report.toJson();
    CHECK(get(json, "passed") == Json(false));
    CHECK(get(json, "configsEvaluated") == Json(std::int64_t(2)));
    CHECK(get(json, "truncated") == Json(false));
    const auto& failures = as<Array>(get(json, "failures"));
    CHECK(failures.size() == 1);
    CHECK(get(failures.front(), "breakingWidth") == Json(std::int64_t(*failure.breakingWidth)));
    CHECK(get(get(failures.front(), "culprit"), "audit") == Json("UnintendedClipping"));
    CHECK(as<Object>(get(failures.front(), "report")).contains("violations"));
}

void minShrinkWidthFloorPinpointsBreakpoint(gfx::FontFace font) {
    UiContext context(font);
    ResponsiveFixture fixture;
    auto config = fixtureConfig();
    config.widths = {640, 200};
    config.minShrinkWidth = 240;

    const auto report = runAuditSweep(fixture.root, context, config);
    CHECK(!report.passed);
    CHECK(report.configsEvaluated == 2);
    CHECK(report.failures.size() == 1);
    const auto& failure = report.failures.front();
    CHECK(failure.width == 200);
    CHECK(failure.breakingWidth.has_value());
    CHECK(*failure.breakingWidth >= 378);
    CHECK(*failure.breakingWidth <= 380);
    CHECK(failure.culprit.has_value());
    CHECK(failure.culprit->audit == "UnintendedClipping");
    CHECK(failure.culprit->semanticId == "responsive/second");
}

void multiThemeDirectionScaleAndJson(gfx::FontFace font) {
    UiContext context(font);
    ResponsiveFixture fixture;
    auto config = fixtureConfig();
    config.widths = {360};
    config.scales = {1.0f, 2.0f};
    config.themes = {Theme::Daylight, Theme::Midnight};
    config.directions = {LayoutDirection::Ltr, LayoutDirection::Rtl};
    config.shrinkBreakingWidth = false;

    const auto report = runAuditSweep(fixture.root, context, config);
    CHECK(!report.passed);
    CHECK(report.configsEvaluated == 8);
    CHECK(report.failures.size() == 8);
    CHECK(report.failures[0].scale == 1.0f);
    CHECK(report.failures[0].theme == Theme::Daylight);
    CHECK(report.failures[0].direction == LayoutDirection::Ltr);
    CHECK(report.failures[1].direction == LayoutDirection::Rtl);
    CHECK(report.failures[2].theme == Theme::Midnight);
    CHECK(report.failures.back().scale == 2.0f);
    CHECK(report.failures.back().theme == Theme::Midnight);
    CHECK(report.failures.back().direction == LayoutDirection::Rtl);

    const auto json = report.toJson();
    const auto& failures = as<Array>(get(json, "failures"));
    CHECK(failures.size() == 8);
    const auto& first = failures.front();
    CHECK(get(first, "width") == Json(std::int64_t(360)));
    CHECK(get(first, "height") == Json(std::int64_t(120)));
    CHECK(get(first, "scale") == Json(1.0));
    CHECK(get(first, "theme") == Json("Daylight"));
    CHECK(get(first, "direction") == Json("Ltr"));
    CHECK(as<Object>(first).contains("report"));
}

void maxConfigCap(gfx::FontFace font) {
    UiContext context(font);
    ResponsiveFixture fixture;
    auto config = fixtureConfig();
    config.widths = {640, 480, 380};
    config.scales = {1.0f, 2.0f};
    config.themes = {Theme::Daylight, Theme::Midnight, Theme::Graphite, Theme::Nord};
    config.directions = {LayoutDirection::Ltr, LayoutDirection::Rtl};
    config.shrinkBreakingWidth = false;

    const auto report = runAuditSweep(fixture.root, context, config);
    CHECK(report.passed);
    CHECK(report.configsEvaluated == 32);
    CHECK(report.truncated);
    CHECK(report.failures.empty());
}

void oversizedPixelBudget(gfx::FontFace font) {
    UiContext context(font);
    ResponsiveFixture fixture;
    auto config = fixtureConfig();
    config.widths = {5000};
    config.height = 5000;
    config.shrinkBreakingWidth = false;

    const auto report = runAuditSweep(fixture.root, context, config);
    CHECK(!report.passed);
    CHECK(report.configsEvaluated == 1);
    CHECK(report.failures.size() == 1);
    const auto& failure = report.failures.front();
    CHECK(failure.width == 5000);
    CHECK(failure.height == 5000);
    CHECK(failure.report.incomplete);
    CHECK(failure.report.incompleteReason == "contrast_pixel_budget_exceeded");
    CHECK(failure.report.violations.empty());
    CHECK(!failure.breakingWidth);
    CHECK(!failure.culprit);
}

void hiDpiPixelBudget(gfx::FontFace font) {
    UiContext context(font);
    ResponsiveFixture fixture;
    auto config = fixtureConfig();
    config.widths = {2500};
    config.height = 2500;
    config.scales = {2.0f};
    config.shrinkBreakingWidth = false;

    const auto report = runAuditSweep(fixture.root, context, config);
    CHECK(!report.passed);
    CHECK(report.configsEvaluated == 1);
    CHECK(report.failures.size() == 1);
    const auto& failure = report.failures.front();
    CHECK(failure.width == 2500);
    CHECK(failure.height == 2500);
    CHECK(failure.scale == 2.0f);
    CHECK(failure.report.incomplete);
    CHECK(failure.report.incompleteReason == "contrast_pixel_budget_exceeded");
    CHECK(failure.report.violations.empty());
}

void throwingPaintRestoresSweepState(gfx::FontFace font) {
    UiContext context(font, themeTokens(Theme::Midnight));
    const auto originalTheme = context.theme;
    context.baseDirection = LayoutDirection::Rtl;
    context.scale = 1.25f;
    context.glyphs.missingGlyphs = 7;
    FixedHeightHost root;
    auto& tofu = root.emplace<Label>("\xEE\x80\x80");
    tofu.semanticId = "throwing/tofu";
    auto& throwing = root.emplace<ThrowingPaint>();
    throwing.semanticId = "throwing/paint";

    auto config = fixtureConfig();
    config.widths = {640};
    bool caught = false;
    try {
        (void)runAuditSweep(root, context, config);
    } catch (const ThrowingPaint::PaintFailure&) {
        caught = true;
    }
    CHECK(caught);
    CHECK(sameThemeSnapshot(context.theme, originalTheme));
    CHECK(context.baseDirection == LayoutDirection::Rtl);
    CHECK(context.scale == 1.25f);
    CHECK(context.glyphs.missingGlyphs == 7);
}

void emptyDimensionsUseDefaults(gfx::FontFace font) {
    UiContext context(font);
    ResponsiveFixture fixture;
    auto config = fixtureConfig();
    config.widths.clear();
    config.scales.clear();
    config.themes.clear();
    config.directions.clear();
    config.shrinkBreakingWidth = false;

    const auto report = runAuditSweep(fixture.root, context, config);
    CHECK(report.passed);
    CHECK(report.configsEvaluated == 1);
    CHECK(!report.truncated);
    CHECK(report.failures.empty());
}

} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT).value();
        responsiveBreakpointAndStateRestore(font);
        minShrinkWidthFloorPinpointsBreakpoint(font);
        multiThemeDirectionScaleAndJson(font);
        maxConfigCap(font);
        oversizedPixelBudget(font);
        hiDpiPixelBudget(font);
        throwingPaintRestoresSweepState(font);
        emptyDimensionsUseDefaults(font);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
