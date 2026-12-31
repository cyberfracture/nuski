// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "report.h"

#include <nuski/canvas/chart_view.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/ui_context.h>
#include <algorithm>
#include <iomanip>
#include <optional>
#include <sstream>

namespace workbench {
using namespace nuski;
using namespace nuski::ui;

inline constexpr std::array<Color, 5> colors{{
    {62, 224, 188}, {149, 185, 255}, {197, 156, 255}, {255, 186, 100}, {255, 133, 162}
}};

inline ThemeTokens palette() {
    auto t = themeTokens(Theme::Midnight);
    t.window = {12, 17, 27};
    t.surface = {21, 29, 43};
    t.surfaceRaised = {25, 35, 51};
    t.surfaceSunken = {14, 21, 33};
    t.divider = {44, 55, 74};
    t.border = {49, 62, 82};
    t.text = {239, 244, 255};
    t.textSecondary = {169, 186, 210};
    t.accent = colors[0];
    t.accentHover = {101, 239, 210};
    t.accentPressed = {54, 199, 168};
    t.onAccent = {8, 30, 30};
    return t;
}

struct Panel final : FlexBox {
    Panel() : FlexBox(Direction::Column, 6.f, 16.f) {}
    void paint(gfx::Painter& painter, UiContext& c) override {
        c.surface(painter, bounds, c.theme.surface, 12, c.theme.border);
    }
};

struct Brand final : Widget {
    Brand() : Widget(SemanticRole::Label, "Nuski benchmark workbench") {
        preferred = {380, 50};
        flexGrow = 1;
        semanticId = "bench/title";
    }
    void paint(gfx::Painter& p, UiContext& c) override {
        auto b = bounds;
        const float y = b.y + b.height * .5f;
        c.fill(p, {b.x, y - 21, 42, 42}, {22, 61, 62}, 11);
        for (int i = 0; i < 3; ++i) {
            float h = 10.f + 6.f * i;
            c.fill(p, {b.x + 10.f + 8.f * i, y + 11.f - h, 6.f, h}, colors[0], 2);
        }
        c.text(p, {b.x + 56, y - 23, b.width - 56, 16}, "NUSKI   /   PERFORMANCE", colors[0], 11, false, true, 650);
        c.text(p, {b.x + 55, y - 6, b.width - 55, 30}, "Benchmark workbench", c.theme.text, 23, false, true, 650);
    }
};

inline std::string decimal(double value, int precision = 1) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(precision) << value;
    return out.str();
}

inline double processMedian(const Row& row, double ProcessSample::*member) {
    std::vector<double> values;
    for (const auto& sample : row.process) {
        if (sample.*member < 0) return -1;
        values.push_back(sample.*member);
    }
    if (values.empty()) return -1;
    std::sort(values.begin(), values.end());
    return (values[(values.size() - 1) / 2] + values[values.size() / 2]) * .5;
}

struct Bar {
    std::size_t id;
    std::string version, backend;
    std::array<double, 3> time;
};

class Ranking final : public Widget {
    std::vector<Bar> bars_;
    std::size_t metric_{};
    double maxTime_{};
    bool desktop_{}, process_{}, metal_{}, d3d_{};
    std::size_t view_{};
    const char* label(std::size_t i) const {
        if (d3d_) return d3dNames[i];
        return metal_ ? metalNames[i] : names[i];
    }
    static constexpr std::array percentiles{"MEDIAN", "P95", "P99"};
    static constexpr std::array resources{"FIRST ms", "CPU %", "RSS MiB"};
    const std::array<const char*, 3>& labels() const { return process_ ? resources : percentiles; }

    std::string reading(double sample) const {
        if (sample < 0) return "n/a";
        if (desktop_ && !process_) return decimal(sample / 1000, 2);
        return decimal(sample);
    }

    const char* unit() const {
        if (d3d_) {
            constexpr std::array units{"GPU DRAW   /   µs", "DXGI WAIT   /   µs", "PRESENT   /   µs", "INTERVAL   /   µs"};
            return units[view_];
        }
        if (metal_) {
            constexpr std::array units{"GPU TIME   /   µs", "HOST TIME   /   µs", "DRAWABLE WAIT   /   ms", "FRAME AGE   /   ms"};
            return units[view_];
        }
        if (process_) return resources[metric_];
        return desktop_ ? "INTERVAL   /   ms" : "TIME PER FRAME   /   µs";
    }

    void header(gfx::Painter& p, UiContext& c) const {
        auto b = bounds;
        c.text(p, {b.x + 4, b.y, 194, 20}, d3d_ ? "NUSKI RENDER PATH" : "FRAMEWORK",
               c.theme.textSecondary, 11, false, true, 600);
        c.text(p, {b.x + 270, b.y, b.width - 560, 20}, unit(), c.theme.textSecondary, 11, false, true, 600);
        for (std::size_t i = 0; i < labels().size(); ++i) {
            c.text(p, {b.right() - 272 + float(i) * 92.f, b.y, 88, 20}, labels()[i],
                   i == metric_ ? colors[0] : c.theme.textSecondary, 11, true, true, 600);
        }
    }

    void row(gfx::Painter& p, UiContext& c, const Bar& bar, float y) const {
        auto b = bounds;
        const auto color = colors[bar.id];
        const float width = b.width - 560;
        const auto factor = maxTime_ > 0 ? float(std::max(0., bar.time[metric_]) / maxTime_) : 0.f;
        c.fill(p, {b.x + 4, y - 13, 4, 26}, color, 2);
        c.text(p, {b.x + 19, y - 18, 205, 20}, std::string(label(bar.id)) + "  " + bar.version,
               c.theme.text, 14, false, true, 600);
        c.text(p, {b.x + 19, y + 1, 243, 17}, bar.backend, c.theme.textSecondary, 11.5f);
        c.fill(p, {b.x + 270, y - 7, width, 14}, c.theme.surfaceSunken, 4);
        c.gradientFill(p, {b.x + 270, y - 7, width * factor, 14}, color,
                       Color{color.r, color.g, color.b, 190}, 4);
        for (std::size_t i = 0; i < labels().size(); ++i) {
            c.text(p, {b.right() - 272 + float(i) * 92.f, y - 12, 88, 24}, reading(bar.time[i]),
                   i == metric_ ? c.theme.text : c.theme.textSecondary, 15, true, true, i == metric_ ? 650 : 400);
        }
    }

public:
    Ranking() : Widget(SemanticRole::Image, "Frame times") {
        semanticId = "bench/ranking";
        preferred = {700, 258};
        flexGrow = 1;
    }
    void update(const Report& report, std::size_t scene, std::size_t metric, bool process, std::size_t view) {
        process_ = process;
        metric_ = metric;
        desktop_ = report.milliseconds(view);
        metal_ = report.metal;
        d3d_ = report.d3d;
        view_ = view;
        maxTime_ = 0;
        bars_.clear();
        for (const auto& r : report.rows) {
            auto values = r.samples(scene, view).time;
            if (process_) values = {processMedian(r, &ProcessSample::firstMs),
                                    processMedian(r, &ProcessSample::cpuPercent),
                                    processMedian(r, &ProcessSample::residentMiB)};
            maxTime_ = std::max(maxTime_, values[metric]);
            bars_.push_back({r.id, r.version, r.backend, values});
        }
        if (!desktop_ && !metal_ && !d3d_) {
            std::stable_sort(bars_.begin(), bars_.end(), [metric](const Bar& a, const Bar& b) {
                return a.time[metric] < b.time[metric];
            });
        }
        accessibleName = labels()[metric];
        if (!process_) describeIntervals(metric);
        for (const auto& bar : bars_)
            accessibleName += ", " + std::string(label(bar.id)) + " " + reading(bar.time[metric]);
    }
    void describeIntervals(std::size_t metric) {
        if (metric == 0) accessibleName = "Median";
        if (metal_ || d3d_) { accessibleName += std::string(" ") + unit(); return; }
        accessibleName += desktop_ ? " desktop interval in milliseconds" : " in microseconds";
    }
    void paint(gfx::Painter& p, UiContext& c) override {
        if (bars_.empty() || bounds.width < 480) return;
        header(p, c);
        const float h = std::min(68.f, (bounds.height - 24.f) / float(bars_.size()));
        for (std::size_t i = 0; i < bars_.size(); ++i) {
            const float y = bounds.y + 24.f + float(i) * h;
            c.fill(p, {bounds.x, y, bounds.width, 1}, c.theme.divider);
            row(p, c, bars_[i], y + h / 2);
        }
    }
};

inline auto chartPoints(const Measurements& data, double unit, std::optional<std::size_t> launchMetric) {
    auto samples = std::make_shared<std::vector<canvas::Sample>>();
    const auto count = launchMetric ? data.launches.size() : data.samples.size();
    samples->reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto value = launchMetric ? data.launches[i][*launchMetric] : data.samples[i];
        samples->push_back({double(i + 1), value / unit});
    }
    return samples;
}

inline void refreshGuide(std::vector<canvas::Series>& series, double refreshHz) {
    if (!series.empty() && refreshHz > 0) {
        const double ms = 1000. / refreshHz;
        auto guide = std::make_shared<std::vector<canvas::Sample>>();
        guide->push_back({1, ms});
        guide->push_back({series.front().samples->back().x, ms});
        series.push_back({"Refresh period", guide, {190, 204, 222, 220}, canvas::ChartType::Line, 1.f});
    }
}

inline void plot(canvas::ChartView& chart, const Report& report, std::size_t scene, std::size_t selected,
                 std::size_t view, std::optional<std::size_t> launchMetric) {
    std::vector<canvas::Series> series;
    for (const auto& row : report.rows) {
        if (selected != ids.size() && selected != row.id) continue;
        const double unit = report.milliseconds(view) ? 1000. : 1.;
        auto samples = chartPoints(row.samples(scene, view), unit, launchMetric);
        if (launchMetric) {
            chart.accessibleName += std::string(". ") + report.labels()[row.id];
            for (auto point : *samples) chart.accessibleName += " " + decimal(point.y, 3);
        }
        auto type = selected == ids.size() ? canvas::ChartType::Line : canvas::ChartType::Area;
        series.push_back({report.labels()[row.id], samples, UiContext::rgba(colors[row.id]), type, 1.8f});
    }
    if (selected != ids.size()) refreshGuide(series, report.refreshHz);
    chart.setSeries(std::move(series));
}
} // namespace workbench
