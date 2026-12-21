// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/canvas/chart_view.h>
#include <nuski/ui/ui_context.h>
#include "../core/float_chars.h"
#include <charconv>

namespace nuski::canvas {
namespace {
using Samples = std::span<const Sample>;
Samples visibleSamples(Samples data, ChartRange x) {
    auto first = std::ranges::lower_bound(data, x.min, {}, &Sample::x);
    auto end = std::ranges::upper_bound(data, x.max, {}, &Sample::x);
    return {first, end};
}

void emitBucket(std::vector<Sample>& out, Samples data) {
    auto low = std::ranges::min_element(data, {}, &Sample::y);
    auto high = std::ranges::max_element(data, {}, &Sample::y);
    if (high < low) std::swap(high, low);
    out.push_back(data.front());
    if (low != data.begin()) out.push_back(*low);
    if (high != low) out.push_back(*high);
    if (high != data.end() - 1) out.push_back(data.back());
}
Sample average(Samples data) {
    Sample sum{};
    for (auto p : data) {
        sum.x += p.x;
        sum.y += p.y;
    }
    return {sum.x / data.size(), sum.y / data.size()};
}

Sample triangle(Sample a, Samples data, Sample c) {
    auto area = [=](Sample b) { return std::abs((a.x - c.x) * (b.y - a.y) - (a.x - b.x) * (c.y - a.y)); };
    return *std::ranges::max_element(data, {}, area);
}
} // namespace

std::vector<Sample> m4(Samples input, ChartRange range, unsigned columns) {
    if (!columns || !(range.max > range.min)) return {};
    auto data = visibleSamples(input, range);
    std::vector<Sample> result;
    result.reserve(std::min<std::size_t>(data.size(), std::size_t(columns) * 4));
    auto column = [&](Sample p) {
        return std::min(double(columns - 1), std::floor((p.x - range.min) / (range.max - range.min) * columns));
    };
    while (!data.empty()) {
        const auto col = column(data.front());
        std::size_t count = 1;
        while (count < data.size() && column(data[count]) == col) ++count;
        emitBucket(result, data.first(count));
        data = data.subspan(count);
    }
    return result;
}

std::vector<Sample> lttb(Samples data, std::size_t threshold) {
    if (!threshold || data.empty()) return {};
    if (threshold >= data.size()) return {data.begin(), data.end()};
    if (threshold == 1) return {data.front()};
    std::vector<Sample> result;
    result.reserve(threshold);
    result.push_back(data.front());
    auto boundary = [&](std::size_t i) {
        if (i > threshold - 2) return data.size();
        return 1 + i * (data.size() - 2) / (threshold - 2);
    };
    for (std::size_t i = 0; i < threshold - 2; ++i) {
        auto a = boundary(i), b = boundary(i + 1), c = boundary(i + 2);
        result.push_back(triangle(result.back(), data.subspan(a, b - a), average(data.subspan(b, c - b))));
    }
    result.push_back(data.back());
    return result;
}

namespace {
ChartRange expand(ChartRange r) {
    if (r.max < r.min) return {};
    if (r.max == r.min) {
        auto delta = std::max(1., std::abs(r.min) * 0.05);
        return {r.min - delta, r.max + delta};
    }
    return r;
}

bool validSeries(const Series& series) {
    if (!series.samples || series.samples->empty()) return false;
    double last = -std::numeric_limits<double>::infinity();
    for (auto point : *series.samples) {
        if (!(std::abs(point.x) <= 1e100 && std::abs(point.y) <= 1e100 && point.x >= last)) return false;
        last = point.x;
    }
    return true;
}

std::string format(double v) {
    char buffer[32];
    auto end = core::detail::toCharsFloat(buffer, buffer + sizeof(buffer), v,
                                          std::chars_format::general, 4);
    return {buffer, end.ptr};
}

template <class F> void ticks(ChartRange range, float length, F paint) {
    double step = (range.max - range.min) / std::clamp(length / 70.f, 2.f, 20.f);
    double power = std::pow(10., std::floor(std::log10(step)));
    double units = step / power;
    step = power * (units <= 1 ? 1 : units <= 2 ? 2 : units <= 5 ? 5 : 10);
    if (!(step > 0)) return;
    double start = std::ceil(range.min / step) * step;
    for (int i = 0; i <= 20; ++i) {
        double v = start + i * step;
        if (v > range.max) break;
        paint(v, format(std::abs(v) < step * 1e-9 ? 0 : v));
    }
}

// Clip line segments at the viewport edges before reducing. This also
// keeps a line visible while zoomed into the gap between two samples.
void appendBoundary(std::vector<Sample>& points, Samples data, double x) {
    auto it = std::ranges::lower_bound(data, x, {}, &Sample::x);
    if (it == data.begin() || it == data.end() || it->x == x) return;
    const auto a = *(it - 1), b = *it;
    Sample edge{x, std::lerp(a.y, b.y, (x - a.x) / (b.x - a.x))};
    if (!points.empty() && points.front().x > x)
        points.insert(points.begin(), edge);
    else
        points.push_back(edge);
}

void includeBoundary(ChartRange& range, Samples data, double x) {
    auto it = std::ranges::lower_bound(data, x, {}, &Sample::x);
    if (it == data.begin() || it == data.end() || it->x == x) return;
    const auto a = *(it - 1), b = *it;
    const double y = std::lerp(a.y, b.y, (x - a.x) / (b.x - a.x));
    range.min = std::min(range.min, y);
    range.max = std::max(range.max, y);
}

void includeRange(ChartRange& range, Samples points) {
    for (auto point : points) {
        range.min = std::min(range.min, point.y);
        range.max = std::max(range.max, point.y);
    }
}

std::size_t nearest(Samples data, double x) {
    auto it = std::ranges::lower_bound(data, x, {}, &Sample::x);
    if (it == data.begin()) return 0;
    if (it == data.end() || x - (it - 1)->x < it->x - x) --it;
    return it - data.begin();
}
} // namespace

ChartView::ChartView() : Widget(ui::SemanticRole::Image, "Chart") { preferred = {480, 260}; }

void ChartView::setSeries(std::vector<Series> series) {
    std::erase_if(series, [](auto& s) { return !validSeries(s); });
    series_ = std::move(series);
    ChartRange r{1e101, -1e101};
    for (auto& s : series_) {
        r.min = std::min(r.min, s.samples->front().x);
        r.max = std::max(r.max, s.samples->back().x);
    }
    setRange(expand(r));
}
void ChartView::setDownsampling(Downsampling mode) {
    mode_ = mode;
    columns_ = 0;
}
void ChartView::setRange(ChartRange r) {
    if (!(r.max > r.min && std::abs(r.min) <= 1e101 && std::abs(r.max) <= 1e101)) return;
    x_ = r;
    columns_ = 0;
    yDirty_ = true;
    hover_.reset();
}
void ChartView::pan(double delta) { setRange({x_.min + delta, x_.max + delta}); }
void ChartView::zoom(double factor, double anchor) {
    if (!(factor > 0)) return;
    setRange({anchor + (x_.min - anchor) / factor, anchor + (x_.max - anchor) / factor});
}
gfx::RectF ChartView::plotBounds() const {
    return {bounds.x + 52, bounds.y + 24, bounds.width - 64, bounds.height - 48};
}
double ChartView::domain(float px) const {
    auto b = plotBounds();
    return x_.min + (px - b.x) / b.width * (x_.max - x_.min);
}
gfx::Vec2 ChartView::position(Sample p) const {
    auto b = plotBounds();
    auto map = [](double v, ChartRange r) { return float(std::clamp((v - r.min) / (r.max - r.min), -2., 3.)); };
    return {b.x + b.width * map(p.x, x_), b.bottom() - b.height * map(p.y, y_)};
}

void ChartView::updateY() {
    if (!yDirty_) return;
    ChartRange r{1e101, -1e101};
    for (const auto& s : series_) {
        const auto data = visibleSamples(*s.samples, x_);
        includeRange(r, data);
        if (s.type == ChartType::Line || s.type == ChartType::Area) {
            includeBoundary(r, *s.samples, x_.min);
            includeBoundary(r, *s.samples, x_.max);
        }
        if (s.type == ChartType::Bar || s.type == ChartType::Area) {
            r.min = std::min(r.min, 0.);
            r.max = std::max(r.max, 0.);
        }
    }
    y_ = expand(r);
    yDirty_ = false;
}

void ChartView::update(unsigned columns) {
    if (columns_ == columns) return;
    columns_ = columns;
    reduced_.clear();
    for (auto& s : series_) {
        const auto data = visibleSamples(*s.samples, x_);
        auto& points = reduced_.emplace_back(mode_ == Downsampling::M4 ? m4(data, x_, columns)
                                                                       : lttb(data, std::max(3u, columns)));
        if (s.type == ChartType::Line || s.type == ChartType::Area) {
            appendBoundary(points, *s.samples, x_.min);
            appendBoundary(points, *s.samples, x_.max);
        }
    }
    updateY();
}

void ChartView::axes(gfx::Painter& p, ui::UiContext& ctx) {
    auto b = plotBounds();
    auto& t = ctx.theme;
    ticks(x_, b.width, [&](double x, const std::string& label) {
        const float px = position({x, y_.min}).x;
        ctx.fill(p, {px, b.y, 1, b.height}, t.divider);
        ctx.text(p, {px - 28, b.bottom() + 2, 56, 18}, label, t.textSecondary, 11, true);
    });
    ticks(y_, b.height, [&](double y, const std::string& label) {
        const float py = position({x_.min, y}).y;
        ctx.fill(p, {b.x, py, b.width, 1}, t.divider);
        ctx.text(p, {bounds.x, py - 9, 50, 18}, label, t.textSecondary, 11);
    });
    ctx.fill(p, {b.x, b.y, 1, b.height}, t.borderStrong);
    ctx.fill(p, {b.x, b.bottom(), b.width, 1}, t.borderStrong);
    float x = b.x;
    for (auto& s : series_) {
        float width = std::min(ctx.width(s.name, 12) + 4, b.right() - x - 16);
        if (width <= 0) break;
        ctx.fill(p, {x, bounds.y + 8, 10, 8}, Color::fromRgba8(s.color.pack()), 2);
        ctx.text(p, {x + 14, bounds.y, width, 22}, s.name, t.text, 12);
        x += width + 24;
    }
}

void ChartView::trace(gfx::Painter& p, ui::UiContext& ctx, std::size_t index) {
    const auto& s = series_[index];
    auto& points = reduced_[index];
    if (points.empty()) return;
    const auto plot = ctx.physical(plotBounds());
    auto pos = [&](Sample point) { return position(point) * ctx.scale; };
    const auto base = pos({x_.min, 0}).y;
    auto prev = pos(points.front());
    if (s.type == ChartType::Area) {
        Canvas2D area(p, ctx.glyphs.atlas, ctx.sprites.atlas, plot, &cache_);
        area.moveTo(prev.x, base);
        for (auto point : points) {
            auto xy = pos(point);
            area.lineTo(xy.x, xy.y);
        }
        area.lineTo(pos(points.back()).x, base);
        area.close();
        auto color = s.color;
        color.a = gfx::Rgba8::multiply(color.a, 80);
        area.fill(color);
    }
    const auto radius = std::max(0.5f, s.width * ctx.scale * 0.5f);
    const auto width = std::max(1.f, 0.8f * plot.width / points.size());
    for (auto point : points) {
        auto xy = pos(point);
        if (s.type == ChartType::Bar)
            p.fillRoundedRect({xy.x - width / 2, std::min(base, xy.y), width, std::abs(base - xy.y)}, {},
                              s.color);
        else if (s.type == ChartType::Scatter)
            p.drawCapsule(xy, xy, 2 * radius, s.color);
        else if (xy.x != prev.x || xy.y != prev.y || points.size() == 1)
            p.drawCapsule(prev, xy, radius, s.color);
        prev = xy;
    }
}

void ChartView::paint(gfx::Painter& p, ui::UiContext& ctx) {
    auto b = plotBounds();
    if (b.empty()) return;
    update(unsigned(std::clamp(std::ceil(ctx.physical(b).width), 1.f, 32768.f)));
    axes(p, ctx);
    p.pushClip(ctx.physical(b));
    for (std::size_t i = 0; i < series_.size(); ++i) trace(p, ctx, i);
    if (contextPtr() && !hovered && !states.pressed) hover_.reset();
    if (hover_) {
        auto sample = hover_->sample;
        auto pt = position(sample);
        ctx.fill(p, {pt.x, b.y, 1, b.height}, ctx.theme.textMuted);
        ctx.fill(p, {b.x, pt.y, b.width, 1}, ctx.theme.textMuted);
        auto label = series_[hover_->series].name + "  " + format(sample.x) + ", " + format(sample.y);
        float w = std::min(b.width, ctx.width(label, 12) + 16);
        gfx::RectF tag{std::min(pt.x + 6, b.right() - w), std::max(b.y, pt.y - 24), w, 22};
        ctx.fill(p, tag, ctx.theme.tooltip, 4);
        ctx.text(p, tag, label, ctx.theme.onTooltip, 12, true);
    }
    p.popClip();
}

void ChartView::pick(float x, float y) {
    hover_.reset();
    if (!ui::contains(plotBounds(), x, y)) return;
    updateY();
    const double target = domain(x);
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < series_.size(); ++i) {
        auto& data = *series_[i].samples;
        auto j = nearest(data, target);
        if (data[j].x < x_.min || data[j].x > x_.max) continue;
        auto pt = position(data[j]);
        auto distance = std::hypot(pt.x - x, pt.y - y);
        if (distance < best) {
            best = distance;
            hover_ = ChartHit{i, j, data[j]};
        }
    }
}

bool ChartView::onPointer(const ui::PointerButtonEvent& e, ui::UiContext&) {
    if (e.button != ui::MouseButton::Left) return false;
    if (e.pressed && !ui::contains(plotBounds(), e.x, e.y)) return false;
    states.pressed = e.pressed;
    lastX_ = e.x;
    pick(e.x, e.y);
    return true;
}
bool ChartView::onMove(const ui::PointerMoveEvent& e, ui::UiContext&) {
    if (plotBounds().empty()) return false;
    if (states.pressed) pan(domain(lastX_) - domain(e.x));
    lastX_ = e.x;
    pick(e.x, e.y);
    return true;
}
bool ChartView::onScroll(const ui::ScrollEvent& e, ui::UiContext&) {
    if (!ui::contains(plotBounds(), e.x, e.y) || !e.deltaY) return false;
    zoom(std::exp(std::clamp(-e.deltaY * 0.12f, -2.f, 2.f)), domain(e.x));
    pick(e.x, e.y);
    return true;
}
} // namespace nuski::canvas
