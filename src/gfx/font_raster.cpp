// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/font.h>

#include <algorithm>
#include <cmath>

namespace nuski::gfx {
namespace {

constexpr double tolerance = 0.25;
constexpr int max_dimension = 4096;
constexpr size_t max_edges = 65536;

FontPoint mid(FontPoint a, FontPoint b) { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }

bool near(FontPoint a, FontPoint b) { return std::hypot(a.x - b.x, a.y - b.y) <= tolerance; }

struct Edge {
    double y0, y1, x0, x1;
    int winding;
    double x(double y) const { return std::lerp(x0, x1, std::clamp((y - y0) / (y1 - y0), 0.0, 1.0)); }
};

struct Polygon {
    std::vector<Edge> edges;
    size_t subdivisions = 2 * max_edges;
    void line(FontPoint a, FontPoint b);
    void quadratic(FontPoint a, FontPoint b, FontPoint c, unsigned depth = 0);
    void cubic(FontPoint a, FontPoint b, FontPoint c, FontPoint d, unsigned depth = 0);
};

void Polygon::line(FontPoint a, FontPoint b) {
    if (a.y == b.y) return;
    if (edges.size() == max_edges) throw font_detail::InvalidFont{};
    int winding = a.y < b.y ? 1 : -1;
    if (winding < 0) std::swap(a, b);
    edges.push_back({a.y, b.y, a.x, b.x, winding});
}

void Polygon::quadratic(FontPoint a, FontPoint b, FontPoint c, unsigned depth) {
    if (near(mid(a, c), b)) {
        line(a, c);
        return;
    }
    if (depth == 20 || !subdivisions) throw font_detail::InvalidFont{};
    --subdivisions;
    auto ab = mid(a, b), bc = mid(b, c), center = mid(ab, bc);
    quadratic(a, ab, center, depth + 1);
    quadratic(center, bc, c, depth + 1);
}

void Polygon::cubic(FontPoint a, FontPoint b, FontPoint c, FontPoint d, unsigned depth) {
    FontPoint first{std::lerp(a.x, d.x, 1.0 / 3), std::lerp(a.y, d.y, 1.0 / 3)};
    FontPoint second{std::lerp(a.x, d.x, 2.0 / 3), std::lerp(a.y, d.y, 2.0 / 3)};
    if (near(first, b) && near(second, c)) {
        line(a, d);
        return;
    }
    if (depth == 20 || !subdivisions) throw font_detail::InvalidFont{};
    --subdivisions;
    auto ab = mid(a, b), bc = mid(b, c), cd = mid(c, d);
    auto left = mid(ab, bc), right = mid(bc, cd), center = mid(left, right);
    cubic(a, ab, left, center, depth + 1);
    cubic(center, right, cd, d, depth + 1);
}

struct Extent {
    double low{}, high{};
    void add(double x) { low = std::min(low, x); high = std::max(high, x); }
};

void quadraticExtent(Extent& extent, double a, double b, double c) {
    if (a + c == 2 * b) return;
    double t = (a - b) / (a - 2 * b + c);
    if (t > 0 && t < 1) extent.add(std::lerp(std::lerp(a, b, t), std::lerp(b, c, t), t));
}

void cubicExtremum(Extent& extent, const std::array<double, 4>& p, double t) {
    if (!(t > 0 && t < 1)) return;
    auto a = std::lerp(p[0], p[1], t), b = std::lerp(p[1], p[2], t), c = std::lerp(p[2], p[3], t);
    extent.add(std::lerp(std::lerp(a, b, t), std::lerp(b, c, t), t));
}

void cubicExtent(Extent& extent, const std::array<double, 4>& p) {
    auto a = p[3] - 3 * p[2] + 3 * p[1] - p[0];
    auto b = 2 * (p[0] - 2 * p[1] + p[2]);
    auto c = p[1] - p[0];
    if (a == 0) {
        if (b != 0) cubicExtremum(extent, p, -c / b);
        return;
    }
    auto discriminant = b * b - 4 * a * c;
    if (discriminant < 0) return;
    double q = -0.5 * (b + std::copysign(std::sqrt(discriminant), b));
    cubicExtremum(extent, p, q / a);
    if (q != 0) cubicExtremum(extent, p, c / q);
}

struct Bounds {
    Extent x, y;
    explicit Bounds(FontPoint p) : x{p.x, p.x}, y{p.y, p.y} {}
    void add(FontPoint p) { x.add(p.x); y.add(p.y); }
    void segment(FontPoint from, const OutlineSegment& s);
};

void Bounds::segment(FontPoint from, const OutlineSegment& s) {
    add(s.to);
    if (s.kind == CurveKind::Quadratic) {
        quadraticExtent(x, from.x, s.control1.x, s.to.x);
        quadraticExtent(y, from.y, s.control1.y, s.to.y);
    } else if (s.kind == CurveKind::Cubic) {
        cubicExtent(x, {from.x, s.control1.x, s.control2.x, s.to.x});
        cubicExtent(y, {from.y, s.control1.y, s.control2.y, s.to.y});
    }
}

void addContour(Polygon& polygon, Bounds& bounds, const OutlineContour& contour,
                double scale, double shift) {
    auto convert = [&](FontPoint p) { return FontPoint{p.x * scale + shift, -p.y * scale}; };
    auto start = convert(contour.start);
    bounds.add(start);
    auto p = start;
    for (const auto& s : contour.segments) {
        OutlineSegment edge{s.kind, convert(s.to), convert(s.control1), convert(s.control2)};
        bounds.segment(p, edge);
        if (s.kind == CurveKind::Line) polygon.line(p, edge.to);
        else if (s.kind == CurveKind::Quadratic) polygon.quadratic(p, edge.control1, edge.to);
        else polygon.cubic(p, edge.control1, edge.control2, edge.to);
        p = edge.to;
    }
    polygon.line(p, start);
}

// Integral over a unit-height strip of clamp(x(y) - column, 0, 1).
double ramp(double a, double b) {
    if (a > b) std::swap(a, b);
    if (b <= 0) return 0;
    if (a >= 1) return 1;
    if (a >= 0 && b <= 1) return (a + b) / 2;
    auto lo = std::max(a, 0.0), hi = std::min(b, 1.0);
    return ((hi - lo) * (hi + lo) / 2 + std::max(b - 1, 0.0)) / (b - a);
}

void spend(size_t& budget, size_t cost) {
    if (cost > budget) throw font_detail::InvalidFont{};
    budget -= cost;
}

void trapezoid(std::span<double> row, const Edge& left, const Edge& right,
               double top, double bottom, int origin, size_t& budget) {
    double l0 = left.x(top) - origin, l1 = left.x(bottom) - origin;
    double r0 = right.x(top) - origin, r1 = right.x(bottom) - origin;
    auto first = static_cast<int>(std::floor(std::clamp(std::min(l0, l1), 0.0, double(row.size()))));
    auto end = static_cast<int>(std::ceil(std::clamp(std::max(r0, r1), 0.0, double(row.size()))));
    if (first >= end) return;
    spend(budget, size_t(end - first));
    for (int x = first; x < end; ++x)
        row[x] += (bottom - top) * (ramp(r0 - x, r1 - x) - ramp(l0 - x, l1 - x));
}

void crossing(std::vector<double>& cuts, const Edge& a, const Edge& b, double top, double bottom) {
    double low = std::max({top, a.y0, b.y0}), high = std::min({bottom, a.y1, b.y1});
    if (low >= high) return;
    auto start = a.x(low) - b.x(low), end = a.x(high) - b.x(high);
    if ((start < 0 && end > 0) || (start > 0 && end < 0))
        cuts.push_back(std::lerp(low, high, start / (start - end)));
}

struct ScanScratch {
    std::vector<const Edge*> active;
    std::vector<const Edge*> order;
    std::vector<double> cuts;
    std::vector<double> coverage;
};

void scanCuts(std::vector<double>& cuts, std::span<const Edge* const> active, double y, size_t& budget) {
    cuts.clear();
    cuts.push_back(y);
    cuts.push_back(y + 1);
    if (!active.empty() && active.size() > budget / active.size()) throw font_detail::InvalidFont{};
    spend(budget, active.size() * active.size());
    for (size_t i = 0; i < active.size(); ++i) {
        const auto& a = *active[i];
        if (a.y0 > y) cuts.push_back(a.y0);
        if (a.y1 < y + 1) cuts.push_back(a.y1);
        for (size_t j = 0; j < i; ++j) crossing(cuts, a, *active[j], y, y + 1);
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
}

void sweep(std::span<double> row, std::span<const Edge* const> active,
           std::vector<const Edge*>& order, double top, double bottom, int origin, size_t& budget) {
    double mid_y = (top + bottom) / 2;
    order.clear();
    spend(budget, active.size());
    for (auto edge : active) {
        if (edge->y0 <= top && edge->y1 >= bottom) order.push_back(edge);
    }
    std::sort(order.begin(), order.end(), [&](auto a, auto b) { return a->x(mid_y) < b->x(mid_y); });
    int winding = 0;
    const Edge* left = nullptr;
    for (auto edge : order) {
        if (!winding) left = edge;
        winding += edge->winding;
        if (!winding) trapezoid(row, *left, *edge, top, bottom, origin, budget);
    }
}

void scan(GlyphBitmap& bitmap, std::vector<Edge>& edges, int top) {
    std::sort(edges.begin(), edges.end(), [](auto a, auto b) { return a.y0 < b.y0; });
    ScanScratch scratch;
    const size_t initialActive = std::min(edges.size(), size_t(64));
    scratch.active.reserve(initialActive);
    scratch.order.reserve(initialActive);
    scratch.cuts.reserve(64);
    scratch.coverage.resize(size_t(bitmap.width));
    size_t next = 0, budget = 16 * 1024 * 1024;
    for (int row = 0; row < bitmap.height; ++row) {
        double y = top + row;
        std::erase_if(scratch.active, [y](auto edge) { return edge->y1 <= y; });
        while (next < edges.size() && edges[next].y0 < y + 1) {
            if (edges[next].y1 > y) scratch.active.push_back(&edges[next]);
            ++next;
        }
        std::fill(scratch.coverage.begin(), scratch.coverage.end(), 0.0);
        scanCuts(scratch.cuts, scratch.active, y, budget);
        for (size_t i = 1; i < scratch.cuts.size(); ++i)
            sweep(scratch.coverage, scratch.active, scratch.order,
                  scratch.cuts[i - 1], scratch.cuts[i], bitmap.bearing_x, budget);
        for (int x = 0; x < bitmap.width; ++x) {
            auto alpha = std::clamp(scratch.coverage[x], 0.0, 1.0);
            bitmap.alpha[size_t(row) * bitmap.width + x] = static_cast<uint8_t>(std::lround(alpha * 255));
        }
    }
}

bool validExtent(double low, double high) {
    return low >= -0x1p24 && high <= 0x1p24 && high - low <= max_dimension;
}

void draw(GlyphBitmap& bitmap, const GlyphOutline& outline, double scale, double shift) {
    auto start = outline.front().start;
    Bounds bounds({start.x * scale + shift, -start.y * scale});
    Polygon polygon;
    for (const auto& contour : outline) addContour(polygon, bounds, contour, scale, shift);
    if (polygon.edges.empty()) return;
    double left = std::floor(bounds.x.low), right = std::ceil(bounds.x.high);
    double top = std::floor(bounds.y.low), bottom = std::ceil(bounds.y.high);
    if (!validExtent(left, right) || !validExtent(top, bottom)) return;
    bitmap.bearing_x = static_cast<int>(left);
    bitmap.bearing_y = -static_cast<int>(top);
    bitmap.width = static_cast<int>(right - left);
    bitmap.height = static_cast<int>(bottom - top);
    if (size_t(bitmap.width) * bitmap.height > 4 * 1024 * 1024) throw font_detail::InvalidFont{};
    bitmap.alpha.resize(size_t(bitmap.width) * bitmap.height);
    scan(bitmap, polygon.edges, static_cast<int>(top));
}

} // namespace

GlyphBitmap FontFace::rasterize(uint16_t glyph, double px_size, unsigned phase) const {
    return rasterize(glyph, px_size, FontInstanceKey{}, phase);
}

GlyphBitmap FontFace::rasterize(uint16_t glyph, double px_size, const FontInstanceKey& instance,
                                unsigned phase) const {
    if (!(px_size > 0 && px_size <= max_dimension) || phase >= 4) return {};
    double scale = px_size / metrics().units_per_em;
    GlyphBitmap bitmap;
    bitmap.advance = glyphMetrics(glyph, instance).advance * scale;
    try {
        auto shape = outline(glyph, instance);
        if (shape && !shape->empty()) draw(bitmap, *shape, scale, phase * 0.25);
    } catch (const font_detail::InvalidFont&) {
        GlyphBitmap empty;
        empty.advance = bitmap.advance;
        return empty;
    }
    return bitmap;
}

} // namespace nuski::gfx
