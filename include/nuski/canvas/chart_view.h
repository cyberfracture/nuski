// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/canvas/canvas2d.h>

namespace nuski::canvas {
struct Sample {
    double x{}, y{};
    bool operator==(const Sample&) const = default;
};
enum class ChartType { Line, Area, Bar, Scatter };
enum class Downsampling { M4, LTTB };
struct Series {
    std::string name;
    std::shared_ptr<const std::vector<Sample>> samples;
    gfx::Rgba8 color{42, 135, 240, 255};
    ChartType type{ChartType::Line};
    float width{1.5f};
};
struct ChartRange {
    double min{}, max{1};
};
struct ChartHit {
    std::size_t series, index;
    Sample sample;
};

// Input is finite and sorted by ascending x. M4 emits distinct sample
// indices in input order, including both extrema of each visible column.
std::vector<Sample> m4(std::span<const Sample>, ChartRange, unsigned columns);
std::vector<Sample> lttb(std::span<const Sample>, std::size_t threshold);

class ChartView : public ui::Widget {
public:
    ChartView();
    void setSeries(std::vector<Series>);
    void setDownsampling(Downsampling mode);
    void setRange(ChartRange);
    ChartRange range() const { return x_; }
    void pan(double delta);
    void zoom(double factor, double anchor);
    std::optional<ChartHit> hover() const { return hover_; }
    gfx::RectF plotBounds() const;
    void paint(gfx::Painter&, ui::UiContext&) override;
    bool onPointer(const ui::PointerButtonEvent&, ui::UiContext&) override;
    bool onMove(const ui::PointerMoveEvent&, ui::UiContext&) override;
    bool onScroll(const ui::ScrollEvent&, ui::UiContext&) override;
    bool canConsumeScroll(float, float dy) const override { return dy != 0; }

private:
    std::vector<Series> series_;
    std::vector<std::vector<Sample>> reduced_;
    ChartRange x_, y_;
    Downsampling mode_{Downsampling::M4};
    unsigned columns_{};
    bool yDirty_{true};
    float lastX_{};
    std::optional<ChartHit> hover_;
    CanvasCache cache_;
    double domain(float px) const;
    gfx::Vec2 position(Sample) const;
    void update(unsigned);
    void updateY();
    void axes(gfx::Painter&, ui::UiContext&);
    void trace(gfx::Painter&, ui::UiContext&, std::size_t);
    void pick(float, float);
};
} // namespace nuski::canvas
