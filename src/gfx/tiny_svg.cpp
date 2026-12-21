// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/painter.h"
#include "../core/float_chars.h"

#include <array>
#include <charconv>
#include <numbers>
#include <utility>

namespace nuski::gfx {
namespace {

constexpr unsigned maxAxis = 2048;
constexpr std::size_t maxPoints = 32768;
constexpr std::size_t maxSvgBytes = 1024 * 1024;
constexpr std::size_t maxWork = 32 * 1024 * 1024;
constexpr float maxCoordinate = 1.0e8f;
constexpr float pi = std::numbers::pi_v<float>;

bool validViewport(unsigned width, unsigned height) {
    return width > 0 && height > 0 && width <= maxAxis && height <= maxAxis;
}

bool validPoint(Vec2 p) {
    return std::abs(p.x) <= maxCoordinate && std::abs(p.y) <= maxCoordinate;
}

float dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
float cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
float length(Vec2 p) { return std::hypot(p.x, p.y); }
Vec2 normal(Vec2 p) { return {-p.y, p.x}; }
Vec2 midpoint(Vec2 a, Vec2 b) { return (a + b) * 0.5f; }

struct Matrix {
    float a{1}, b{}, c{}, d{1}, x{}, y{};

    Vec2 map(Vec2 p) const { return {a * p.x + c * p.y + x, b * p.x + d * p.y + y}; }
    Matrix operator*(Matrix m) const {
        const auto t = map({m.x, m.y});
        return {a * m.a + c * m.b, b * m.a + d * m.b, a * m.c + c * m.d,
                b * m.c + d * m.d, t.x, t.y};
    }
    float scale() const { return std::max(length({a, b}), length({c, d})) * 1.415f; }
    std::optional<Matrix> inverse() const;
};

std::optional<Matrix> Matrix::inverse() const {
    const float det = a * d - b * c;
    if (det == 0 || !std::isfinite(det)) return {};
    Matrix inv{d / det, -b / det, -c / det, a / det, 0, 0};
    const auto t = inv.map({-x, -y});
    inv.x = t.x;
    inv.y = t.y;
    return inv;
}

struct Edge {
    double x, y, end, slope;
    int winding;
    unsigned group;

    double at(double t) const { return x + (t - y) * slope; }
};

class Edges {
public:
    bool add(std::span<const Vec2> points, Matrix transform);
    bool appendEdge(Vec2 prev, Vec2 next);
    std::vector<Edge> list;
    std::array<bool, 65> evenOdd{};
    unsigned group{};
};

bool Edges::appendEdge(Vec2 prev, Vec2 next) {
    if (!validPoint(prev) || !validPoint(next)) return false;
    if (prev.y == next.y) return true;
    const bool rising = prev.y < next.y;
    const auto low = rising ? prev : next;
    const auto high = rising ? next : prev;
    list.push_back({low.x, low.y, high.y, (double(high.x) - low.x) / (double(high.y) - low.y),
                    rising ? 1 : -1, group});
    return true;
}

bool Edges::add(std::span<const Vec2> points, Matrix transform) {
    if (points.size() < 2) return true;
    if (points.size() > maxPoints * 8 - list.size()) return false;
    Vec2 prev = transform.map(points.back());
    for (const auto point : points) {
        const auto next = transform.map(point);
        if (!appendEdge(prev, next)) return false;
        prev = next;
    }
    return true;
}

struct Budget {
    std::size_t work = maxWork;

    bool spend(std::size_t count) {
        if (count > work) return false;
        work -= count;
        return true;
    }
};

struct Surface {
    unsigned width, height;
    Budget& budget;
    const Edges& geometry;
    std::vector<double> row;
    std::vector<const Edge*> active, ordered;
    std::vector<double> cuts;
    std::size_t next{};

    Surface(unsigned w, unsigned h, Budget& limit, const Edges& edges)
        : width(w), height(h), budget(limit), geometry(edges), row(w) {}
    bool scanRow(std::span<const Edge> edges, unsigned y);
    bool collectCuts(double y);
    bool crossings(double y);
    bool addBand(double low, double high);
    bool integrate(double low, double high);
    bool addSpan(const Edge& left, const Edge& right, double low, double high);
};

void edgeCrossing(const Edge& a, const Edge& b, double low, double high, std::vector<double>& cuts) {
    low = std::max({low, a.y, b.y});
    high = std::min({high, a.end, b.end});
    if (low >= high) return;
    const double d0 = a.at(low) - b.at(low), d1 = a.at(high) - b.at(high);
    if (d0 * d1 < 0) cuts.push_back(low + (high - low) * (d0 / (d0 - d1)));
}

double edgeLeftPosition(const Edge& edge, double y) {
    return edge.at(edge.slope < 0 ? std::min(edge.end, y + 1) : std::max(edge.y, y));
}

bool scanEdgeCrossings(const std::vector<const Edge*>& active, std::size_t i, double y,
                       Budget& budget, std::vector<double>& cuts) {
    const auto& a = *active[i];
    const auto right = a.at(a.slope < 0 ? std::max(a.y, y) : std::min(a.end, y + 1));
    for (std::size_t j = i + 1; j < active.size(); ++j) {
        if (active.size() > 12 && edgeLeftPosition(*active[j], y) > right) break;
        if (!budget.spend(1)) return false;
        edgeCrossing(a, *active[j], y, y + 1, cuts);
    }
    return true;
}

// A densely sampled area chart can span thousands of disjoint edges
// per row. Test only pairs whose horizontal intervals actually overlap.
bool Surface::crossings(double y) {
    if (active.size() > 12) {
        std::ranges::sort(active, {}, [y](const Edge* edge) { return edgeLeftPosition(*edge, y); });
    }
    for (std::size_t i = 0; i < active.size(); ++i) {
        if (!scanEdgeCrossings(active, i, y, budget, cuts)) return false;
        if (cuts.size() > 65536) return false;
    }
    return true;
}

bool Surface::collectCuts(double y) {
    const double end = y + 1;
    cuts.assign({y, end});
    if (!budget.spend(active.size())) return false;
    for (auto* edge : active) {
        if (edge->y > y) cuts.push_back(edge->y);
        if (edge->end < end) cuts.push_back(edge->end);
    }
    if (!crossings(y)) return false;
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    return true;
}

// The mean of clamp(x, 0, 1) for a line moving from a to b in a band.
double rampIntegral(double a, double b) {
    if (a > b) std::swap(a, b);
    if (b <= 0) return 0;
    if (a >= 1) return 1;
    if (a >= 0 && b <= 1) return (a + b) * 0.5;
    const double low = std::max(a, 0.0), high = std::min(b, 1.0);
    return ((high - low) * (high + low) * 0.5 + std::max(b - 1, 0.0)) / (b - a);
}

bool Surface::addSpan(const Edge& left, const Edge& right, double low, double high) {
    const double l0 = left.at(low), l1 = left.at(high), r0 = right.at(low), r1 = right.at(high);
    const auto from = unsigned(std::clamp(std::min(l0, l1), 0.0, double(width)));
    const auto to = unsigned(std::clamp(std::ceil(std::max(r0, r1)), double(from), double(width)));
    if (!budget.spend(to - from)) return false;
    for (unsigned x = from; x < to; ++x) {
        row[x] += (rampIntegral(r0 - x, r1 - x) - rampIntegral(l0 - x, l1 - x)) * (high - low);
    }
    return true;
}

bool Surface::addBand(double low, double high) {
    if (high <= low) return true;
    if (!budget.spend(active.size())) return false;
    const double middle = (low + high) * 0.5;
    ordered.clear();
    for (const auto* edge : active) {
        if (edge->y <= middle && middle < edge->end) ordered.push_back(edge);
    }
    std::sort(ordered.begin(), ordered.end(), [middle](const Edge* a, const Edge* b) {
        return a->at(middle) < b->at(middle);
    });

    return integrate(low, high);
}

bool Surface::integrate(double low, double high) {
    // Integrate only intervals inside the shape and every clip. Including
    // clip edges in the same sweep avoids multiplying partial coverages.
    std::array<int, 65> winding{};
    unsigned missing = geometry.group + 1;
    const Edge* left = nullptr;
    for (const auto* edge : ordered) {
        auto& w = winding[edge->group];
        if (!w) --missing;
        w = geometry.evenOdd[edge->group] ? (w ^ 1) : w + edge->winding;
        if (!w) ++missing;
        if (left && !addSpan(*left, *edge, low, high)) return false;
        left = missing ? nullptr : edge;
    }
    return true;
}

bool Surface::scanRow(std::span<const Edge> edges, unsigned y) {
    std::fill(row.begin(), row.end(), 0.0);
    std::erase_if(active, [y](const Edge* edge) { return edge->end <= y; });
    while (next < edges.size() && edges[next].y < y + 1) {
        if (edges[next].end > y) active.push_back(&edges[next]);
        ++next;
    }
    if (active.empty()) return true;
    if (!collectCuts(y)) return false;
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        if (!addBand(cuts[i - 1], cuts[i])) return false;
    }
    return true;
}

std::uint8_t byte(double value) {
    return std::uint8_t(std::min(std::max(0.0, value), 255.0) + 0.5);
}

std::uint8_t coverageByte(double coverage) { return byte(coverage * 255); }

template<class WriteRow>
bool rasterize(Edges& edges, unsigned width, unsigned height, Budget& budget, WriteRow write) {
    if (edges.list.empty()) return true;
    if (!budget.spend(std::size_t(width) * height)) return false;
    std::sort(edges.list.begin(), edges.list.end(), [](const Edge& a, const Edge& b) { return a.y < b.y; });
    Surface surface(width, height, budget, edges);
    for (unsigned y = 0; y < height; ++y) {
        if (!surface.scanRow(edges.list, y)) return false;
        write(y, surface.row);
    }
    return true;
}

unsigned arcSteps(float sweep, float radius, float tolerance) {
    // A chord spanning angle t has sagitta <= radius * t*t / 8.
    const float angle = std::min(pi * 0.25f, std::sqrt(8 * tolerance / std::max(radius, tolerance)));
    return unsigned(std::clamp(std::ceil(std::abs(sweep) / angle), 1.0f, float(maxPoints)));
}

struct Ellipse {
    Vec2 center, axisX, axisY;
    Vec2 at(float angle) const { return center + axisX * std::cos(angle) + axisY * std::sin(angle); }
};

std::vector<Vec2> ellipsePoints(Ellipse ellipse, float radius, float tolerance) {
    const auto count = arcSteps(2 * pi, radius, tolerance);
    std::vector<Vec2> points;
    points.reserve(count);
    for (unsigned i = 0; i < count; ++i) points.push_back(ellipse.at(2 * pi * (float(i) / count)));
    return points;
}

struct StrokeEdges {
    Edges& edges;
    Matrix transform;
    PathStroke style;
    float tolerance;

    bool polygon(std::span<Vec2> points);
    bool segment(Vec2 from, Vec2 to, Vec2 direction);
    bool disk(Vec2 center);
    bool join(Vec2 point, Vec2 before, Vec2 after);
    bool cap(Vec2 point, Vec2 out);
    bool segments(std::span<const Vec2> points, bool closed);
    bool contour(const PathContour& path);
};

bool StrokeEdges::polygon(std::span<Vec2> points) {
    float area = 0;
    for (std::size_t i = 2; i < points.size(); ++i)
        area += cross(points[i - 1] - points[0], points[i] - points[0]);
    if (area < 0) std::reverse(points.begin(), points.end());
    return edges.add(points, transform);
}

bool StrokeEdges::segment(Vec2 from, Vec2 to, Vec2 direction) {
    const auto n = normal(direction) * (style.width * 0.5f);
    Vec2 quad[]{from - n, to - n, to + n, from + n};
    return polygon(quad);
}

bool StrokeEdges::disk(Vec2 center) {
    const float radius = style.width * 0.5f;
    auto points = ellipsePoints({center, {radius, 0}, {0, radius}}, radius, tolerance);
    return polygon(points);
}

bool StrokeEdges::join(Vec2 point, Vec2 before, Vec2 after) {
    if (style.join == LineJoin::Round) return disk(point);
    const float turn = cross(before, after);
    if (std::abs(turn) < 1.0e-6f) return true;
    const float halfWidth = style.width * 0.5f;
    const float offset = turn > 0 ? -halfWidth : halfWidth;
    const auto a = normal(before) * offset, b = normal(after) * offset;
    const auto tip = a + before * (cross(b - a, after) / turn);
    if (style.join == LineJoin::Miter && length(tip) <= style.miterLimit * halfWidth) {
        Vec2 quad[]{point, point + a, point + tip, point + b};
        return polygon(quad);
    }
    Vec2 tri[]{point, point + a, point + b};
    return polygon(tri);
}

bool StrokeEdges::cap(Vec2 point, Vec2 out) {
    if (style.cap == LineCap::Round) return disk(point);
    if (style.cap == LineCap::Square) return segment(point, point + out * (style.width * 0.5f), out);
    return true;
}

Vec2 direction(Vec2 a, Vec2 b) {
    const auto delta = b - a;
    const float size = length(delta);
    return size > 0 ? Vec2{delta.x / size, delta.y / size} : Vec2{};
}

bool samePoint(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }

bool StrokeEdges::segments(std::span<const Vec2> points, bool closed) {
    const auto count = points.size() - (closed ? 0 : 1);
    auto before = direction(points.back(), points.front());
    for (std::size_t i = 0; i < count; ++i) {
        const auto to = points[(i + 1) % points.size()];
        const auto after = direction(points[i], to);
        if (!segment(points[i], to, after)) return false;
        if ((i != 0 || closed) && !join(points[i], before, after)) return false;
        before = after;
    }
    if (closed) return true;
    return cap(points.front(), direction(points[1], points[0])) && cap(points.back(), before);
}

bool StrokeEdges::contour(const PathContour& path) {
    auto points = path.points;
    points.erase(std::unique(points.begin(), points.end(), samePoint), points.end());
    if (path.closed && points.size() > 1 && samePoint(points.front(), points.back())) points.pop_back();
    if (points.empty()) return true;
    if (points.size() == 1) return cap(points[0], {-1, 0}) && cap(points[0], {1, 0});
    return segments(points, path.closed);
}

bool buildEdges(Edges& edges, std::span<const PathContour> path, Matrix transform, PathStroke stroke) {
    if (path.size() > maxPoints) return false;
    std::size_t remaining = maxPoints;
    StrokeEdges outline{edges, transform, stroke, 0.12f / std::max(transform.scale(), 0.001f)};
    for (const auto& contour : path) {
        if (contour.points.size() > remaining) return false;
        remaining -= contour.points.size();
        if (stroke.width > 0) {
            if (!outline.contour(contour)) return false;
        } else if (!edges.add(contour.points, transform)) {
            return false;
        }
    }
    return true;
}

double dashCycle(std::span<const float> pattern) {
    double cycle = 0;
    for (float v : pattern) {
        if (!(v >= 0 && v <= maxCoordinate)) return 0;
        cycle += v;
    }
    return pattern.size() % 2 ? cycle * 2 : cycle;
}

struct DashCursor {
    std::span<const float> pattern;
    std::size_t index{};
    double remaining{};
    bool on{true}, newRun{true};

    void advance() {
        index = (index + 1) % pattern.size();
        remaining = pattern[index];
        on = !on;
    }

    bool start(float offset) {
        const double cycle = dashCycle(pattern);
        if (!cycle || !std::isfinite(offset)) return false;
        double phase = std::fmod(offset, cycle);
        if (phase < 0) phase += cycle;
        if (phase >= cycle) phase = 0;
        remaining = pattern.front();
        while (phase > 0 && phase >= remaining) {
            phase -= remaining;
            advance();
        }
        remaining -= phase;
        return true;
    }

    bool segment(Vec2 a, Vec2 b, std::vector<PathContour>& out, std::size_t& budget) {
        const auto delta = b - a;
        const double distance = length(delta);
        double pos = 0;
        while (pos < distance) {
            if (!budget) return false;
            --budget;
            const double step = std::min(distance - pos, remaining);
            if (on) {
                if (newRun) out.emplace_back();
                newRun = false;
                auto& points = out.back().points;
                if (points.empty()) points.push_back(a + delta * float(pos / distance));
                points.push_back(pos + step >= distance ? b : a + delta * float((pos + step) / distance));
            }
            pos += step;
            remaining -= step;
            if (remaining == 0) {
                if (on) newRun = true;
                advance();
            }
        }
        return true;
    }
};

bool dashContour(const PathContour& contour, DashCursor cursor, std::vector<PathContour>& out,
                 std::size_t& budget) {
    auto& points = contour.points;
    if (points.empty()) return true;
    const auto first = out.size();
    for (std::size_t i = 1; i < points.size() + contour.closed; ++i) {
        if (!cursor.segment(points[i - 1], points[i % points.size()], out, budget)) return false;
    }
    if (out.size() == first) return true;
    if (!contour.closed || !samePoint(out[first].points.front(), out.back().points.back())) return true;
    if (first + 1 == out.size()) {
        out[first].closed = true;
        return true;
    }
    auto& tail = out.back().points;
    auto& head = out[first].points;
    tail.insert(tail.end(), head.begin() + 1, head.end());
    head = std::move(tail);
    out.pop_back();
    return true;
}

bool strokeEdges(Edges& edges, std::span<const PathContour> path, Matrix m, PathStroke pen,
                 std::span<const float> dashes, float offset) {
    DashCursor initial{dashes};
    if (pen.width == 0 || dashes.empty() || !initial.start(offset)) return buildEdges(edges, path, m, pen);
    std::vector<PathContour> runs;
    std::size_t budget = maxPoints;
    for (const auto& contour : path) {
        if (!dashContour(contour, initial, runs, budget)) return false;
    }
    return buildEdges(edges, runs, m, pen);
}

bool blank(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool lower(char c) { return c >= 'a' && c <= 'z'; }
bool letter(char c) { return lower(c) || (c >= 'A' && c <= 'Z'); }

std::string_view trim(std::string_view value) {
    while (!value.empty() && blank(value.front())) value.remove_prefix(1);
    while (!value.empty() && blank(value.back())) value.remove_suffix(1);
    return value;
}

struct Reader {
    std::string_view text;

    void spaces();
    bool take(char c);
    char peek() const { return text.empty() ? '\0' : text.front(); }
    bool number(float& result);
    bool point(Vec2& result) { return number(result.x) && number(result.y); }
    bool flag(bool& result);
    std::string_view name();
};

void Reader::spaces() {
    while (!text.empty() && blank(text.front())) text.remove_prefix(1);
}

bool Reader::take(char c) {
    if (text.empty() || text.front() != c) return false;
    text.remove_prefix(1);
    return true;
}

bool Reader::number(float& result) {
    spaces();
    if (take(',')) spaces();
    take('+');
    if (text.empty()) return false;
    const auto end = text.data() + text.size();
    const auto parsed = core::detail::fromCharsFloat(text.data(), end, result);
    if (parsed.ec != std::errc{} || !(std::abs(result) <= maxCoordinate)) return false;
    text.remove_prefix(std::size_t(parsed.ptr - text.data()));
    return true;
}

bool Reader::flag(bool& result) {
    spaces();
    if (take(',')) spaces();
    if (take('0')) { result = false; return true; }
    if (take('1')) { result = true; return true; }
    return false;
}

bool nameChar(char c) {
    return letter(c) || digit(c) || c == '-' || c == '_' || c == ':';
}

std::string_view Reader::name() {
    std::size_t count = 0;
    while (count < text.size() && nameChar(text[count])) ++count;
    const auto name = text.substr(0, count);
    text.remove_prefix(count);
    return name;
}

float scalar(std::string_view text, float fallback) {
    if (text.empty()) return fallback;
    Reader input{text};
    float result{};
    if (!input.number(result)) return fallback;
    const auto unit = trim(input.text);
    if (unit == "%") return result * 0.01f;
    return unit.empty() || unit == "px" ? result : fallback;
}

bool matrixFromNumbers(std::string_view name, std::span<const float> values, Matrix& m) {
    if (name == "matrix" && values.size() == 6) {
        m = {values[0], values[1], values[2], values[3], values[4], values[5]};
        return true;
    }
    if (values.empty() || values.size() > 2) return false;
    if (name == "translate") {
        m.x = values[0];
        if (values.size() == 2) m.y = values[1];
        return true;
    }
    if (name == "scale") {
        m.a = values[0];
        m.d = values.back();
        return true;
    }
    return false;
}

bool matrixFromAngle(std::string_view name, std::span<const float> values, Matrix& m) {
    if (values.empty()) return false;
    const float radians = values[0] * (pi / 180);
    if (name == "rotate" && (values.size() == 1 || values.size() == 3)) {
        const float sine = std::sin(radians), cosine = std::cos(radians);
        m = {cosine, sine, -sine, cosine, 0, 0};
        if (values.size() == 3) {
            const Vec2 center{values[1], values[2]};
            const auto delta = center - m.map(center);
            m.x = delta.x;
            m.y = delta.y;
        }
        return true;
    }
    if (values.size() != 1) return false;
    if (name == "skewX") { m.c = std::tan(radians); return true; }
    if (name == "skewY") { m.b = std::tan(radians); return true; }
    return false;
}

bool readTransform(Reader& input, Matrix& m) {
    const auto name = input.name();
    input.spaces();
    if (!input.take('(')) return false;
    std::array<float, 6> values{};
    std::size_t count = 0;
    input.spaces();
    while (!input.take(')')) {
        if (count == values.size() || !input.number(values[count++])) return false;
        input.spaces();
    }
    const auto args = std::span(values).first(count);
    return matrixFromNumbers(name, args, m) || matrixFromAngle(name, args, m);
}

bool parseTransform(std::string_view value, Matrix& result) {
    Reader input{trim(value)};
    while (!input.text.empty()) {
        Matrix next;
        if (!readTransform(input, next)) return false;
        result = result * next;
        if (!validPoint({result.x, result.y}) || !(result.scale() <= maxCoordinate)) return false;
        input.spaces();
        if (input.take(',')) input.spaces();
    }
    return true;
}

struct Cubic { Vec2 a, b, c, d; };

bool flatEnough(Cubic curve, float tolerance) {
    const auto delta = (curve.d - curve.a) * (1.0f / 3);
    return length(curve.b - (curve.a + delta)) <= tolerance &&
           length(curve.c - (curve.d - delta)) <= tolerance;
}

struct PathBuilder {
    std::vector<PathContour>& path;
    float tolerance;
    std::size_t remaining = maxPoints;
    Vec2 current{}, control{};
    char previous{};

    bool add(Vec2 p);
    bool move(Vec2 p);
    bool cubic(Cubic curve, unsigned depth = 0);
    bool close();
};

bool PathBuilder::add(Vec2 p) {
    if (path.empty() || remaining == 0 || !validPoint(p)) return false;
    --remaining;
    current = p;
    path.back().points.push_back(p);
    return true;
}

bool PathBuilder::move(Vec2 point) {
    path.emplace_back();
    return add(point);
}

bool PathBuilder::cubic(Cubic curve, unsigned depth) {
    if (depth >= 18 || flatEnough(curve, tolerance)) return add(curve.d);
    const auto ab = midpoint(curve.a, curve.b), bc = midpoint(curve.b, curve.c);
    const auto cd = midpoint(curve.c, curve.d), l = midpoint(ab, bc), r = midpoint(bc, cd);
    const auto center = midpoint(l, r);
    return cubic({curve.a, ab, l, center}, depth + 1) && cubic({center, r, cd, curve.d}, depth + 1);
}

bool PathBuilder::close() {
    if (path.empty()) return false;
    path.back().closed = true;
    current = path.back().points.front();
    return true;
}

struct Arc {
    Vec2 radii;
    float rotation{};
    bool large{}, sweep{};
    Vec2 end;
};

bool readArc(Reader& reader, Arc& arc) {
    return reader.point(arc.radii) && reader.number(arc.rotation) &&
           reader.flag(arc.large) && reader.flag(arc.sweep) && reader.point(arc.end);
}

struct ArcCurve {
    Ellipse ellipse;
    float start{}, sweep{}, radius{};
};

std::optional<ArcCurve> arcCurve(Vec2 from, Arc arc) {
    const float radians = arc.rotation * (pi / 180);
    const Vec2 xAxis{std::cos(radians), std::sin(radians)}, yAxis = normal(xAxis);
    const auto half = (from - arc.end) * 0.5f;
    // Double keeps radii correction finite for tiny input radii and very large endpoints.
    const double u = double(dot(half, xAxis)) / arc.radii.x;
    const double v = double(dot(half, yAxis)) / arc.radii.y;
    const double fit = std::max(1.0, std::hypot(u, v));
    const double p = u / fit, q = v / fit;
    const double unit = std::max(std::hypot(p, q), 1.0e-100);
    const double side = (arc.large == arc.sweep ? -1 : 1) * std::sqrt(std::max(1 - unit * unit, 0.0)) / unit;
    const double cu = side * q, cv = -side * p;
    if (std::max(arc.radii.x, arc.radii.y) * fit > maxCoordinate) return {};
    const Vec2 axisX = xAxis * float(arc.radii.x * fit), axisY = yAxis * float(arc.radii.y * fit);
    const auto center = midpoint(from, arc.end) + axisX * float(cu) + axisY * float(cv);
    const float start = float(std::atan2(q - cv, p - cu));
    float sweep = float(std::atan2(-q - cv, -p - cu)) - start;
    if (arc.sweep && sweep < 0) sweep += 2 * pi;
    if (!arc.sweep && sweep > 0) sweep -= 2 * pi;
    return ArcCurve{{center, axisX, axisY}, start, sweep, std::max(length(axisX), length(axisY))};
}

bool appendArc(PathBuilder& path, Arc arc) {
    arc.radii = {std::abs(arc.radii.x), std::abs(arc.radii.y)};
    if (samePoint(path.current, arc.end)) return true;
    if (arc.radii.x == 0 || arc.radii.y == 0) return path.add(arc.end);
    const auto curve = arcCurve(path.current, arc);
    if (!curve) return false;
    const auto count = arcSteps(curve->sweep, curve->radius, path.tolerance);
    if (count > path.remaining) return false;
    for (unsigned i = 1; i < count; ++i) {
        if (!path.add(curve->ellipse.at(curve->start + curve->sweep * (float(i) / count)))) return false;
    }
    return path.add(arc.end);
}

char upper(char c) { return lower(c) ? char(c - 'a' + 'A') : c; }

bool lineCommand(PathBuilder& path, Reader& reader, char code, Vec2 offset) {
    auto end = path.current;
    if (code == 'H') {
        if (!reader.number(end.x)) return false;
        end.x += offset.x;
    } else if (code == 'V') {
        if (!reader.number(end.y)) return false;
        end.y += offset.y;
    } else {
        if (!reader.point(end)) return false;
        end = end + offset;
    }
    if (code == 'M') return path.move(end);
    return path.add(end);
}

bool cubicCommand(PathBuilder& path, Reader& reader, char code, Vec2 offset) {
    Vec2 first, second, end;
    if (code == 'S') {
        const bool reflected = path.previous == 'C' || path.previous == 'S';
        first = reflected ? path.current * 2 - path.control : path.current;
    } else {
        if (!reader.point(first)) return false;
        first = first + offset;
    }
    if (!reader.point(second) || !reader.point(end)) return false;
    path.control = second + offset;
    return path.cubic({path.current, first, path.control, end + offset});
}

bool quadraticCommand(PathBuilder& path, Reader& reader, char code, Vec2 offset) {
    Vec2 control, end;
    if (code == 'T') {
        const bool reflected = path.previous == 'Q' || path.previous == 'T';
        control = reflected ? path.current * 2 - path.control : path.current;
    } else {
        if (!reader.point(control)) return false;
        control = control + offset;
    }
    if (!reader.point(end)) return false;
    end = end + offset;
    path.control = control;
    return path.cubic({path.current, path.current + (control - path.current) * (2.0f / 3),
                       end + (control - end) * (2.0f / 3), end});
}

bool arcPathCommand(PathBuilder& path, Reader& reader, Vec2 offset) {
    Arc arc;
    if (!readArc(reader, arc)) return false;
    arc.end = arc.end + offset;
    return appendArc(path, arc);
}

bool linePathCommand(PathBuilder& path, Reader& reader, char code, Vec2 offset) {
    return std::string_view("MLHV").find(code) != std::string_view::npos &&
           lineCommand(path, reader, code, offset);
}

bool pathCommand(PathBuilder& path, Reader& reader, char command) {
    const auto code = upper(command);
    const Vec2 offset = lower(command) ? path.current : Vec2{};
    if (code == 'Z') return path.close();
    if (code == 'C' || code == 'S') return cubicCommand(path, reader, code, offset);
    if (code == 'Q' || code == 'T') return quadraticCommand(path, reader, code, offset);
    if (code == 'A') return arcPathCommand(path, reader, offset);
    return linePathCommand(path, reader, code, offset);
}

bool continueClosedPath(PathBuilder& path, char code) {
    if (code == 'M' || code == 'Z' || path.path.empty() || !path.path.back().closed) return true;
    return path.move(path.current);
}

char consumePathCommand(Reader& reader, char command) {
    if (!letter(reader.peek())) return command;
    command = reader.peek();
    reader.text.remove_prefix(1);
    return command;
}

char repeatedPathCommand(char command, char code) {
    if (code == 'M') return lower(command) ? 'l' : 'L';
    if (code == 'Z') return 0;
    return command;
}

bool parsePathStep(Reader& reader, PathBuilder& path, char& command) {
    command = consumePathCommand(reader, command);
    const auto code = upper(command);
    if (path.path.empty() && code != 'M') return false;
    if (!continueClosedPath(path, code) || !pathCommand(path, reader, command)) return false;
    path.previous = code;
    command = repeatedPathCommand(command, code);
    reader.spaces();
    return true;
}

bool parsePath(std::string_view value, PathBuilder& path) {
    Reader reader{trim(value)};
    char command{};
    while (!reader.text.empty()) {
        if (!parsePathStep(reader, path, command)) return false;
    }
    return true;
}

struct Attribute { std::string_view name, value; };

struct Tag {
    std::string_view name;
    std::vector<Attribute> attributes;
    bool closing{}, selfClosing{};

    std::string_view get(std::string_view key) const;
    std::string_view property(std::string_view key) const;
    float number(std::string_view key, float fallback = 0) const { return scalar(get(key), fallback); }
};

std::string_view Tag::get(std::string_view key) const {
    for (const auto& attribute : attributes) {
        if (attribute.name == key) return attribute.value;
    }
    return {};
}

Attribute takeStyleDeclaration(std::string_view& style) {
    std::size_t end = 0;
    auto split = std::string_view::npos;
    while (end < style.size() && style[end] != ';') {
        if (style[end] == ':' && split == std::string_view::npos) split = end;
        ++end;
    }
    const auto declaration = style.substr(0, end);
    style.remove_prefix(end < style.size() ? end + 1 : end);
    if (split == std::string_view::npos) return {};
    return {trim(declaration.substr(0, split)), trim(declaration.substr(split + 1))};
}

std::string_view Tag::property(std::string_view key) const {
    auto style = get("style");
    std::string_view result;
    while (!style.empty()) {
        const auto declaration = takeStyleDeclaration(style);
        if (declaration.name == key) result = declaration.value;
    }
    return result.empty() ? get(key) : result;
}

bool readAttribute(Reader& input, Tag& tag) {
    if (tag.attributes.size() >= 48) return false;
    const auto name = input.name();
    input.spaces();
    if (name.empty() || !input.take('=')) return false;
    input.spaces();
    const char quote = input.peek();
    if (quote != '\'' && quote != '"') return false;
    input.text.remove_prefix(1);
    const auto end = input.text.find(quote);
    if (end == std::string_view::npos) return false;
    tag.attributes.push_back({name, input.text.substr(0, end)});
    input.text.remove_prefix(end + 1);
    return true;
}

bool readTag(Reader& input, Tag& tag) {
    tag.closing = input.take('/');
    tag.name = input.name();
    if (tag.name.empty()) return false;
    input.spaces();
    if (tag.closing) return input.take('>');
    while (!input.take('>')) {
        if (input.take('/')) {
            tag.selfClosing = true;
            return input.take('>');
        }
        if (!readAttribute(input, tag)) return false;
        input.spaces();
    }
    return true;
}

bool skipMarkup(Reader& input, std::string_view terminator) {
    const auto end = input.text.find(terminator);
    if (end == std::string_view::npos) return false;
    input.text.remove_prefix(end + terminator.size());
    return true;
}

Rgba8 hexChannels(std::uint32_t rgb, std::size_t size) {
    if (size == 3 || size == 4) {
        if (size == 3) rgb = (rgb << 4) | 15;
        return Rgba8{std::uint8_t(((rgb >> 12) & 15) * 17), std::uint8_t(((rgb >> 8) & 15) * 17),
                     std::uint8_t(((rgb >> 4) & 15) * 17), std::uint8_t((rgb & 15) * 17)};
    }
    if (size == 6) rgb = (rgb << 8) | 255;
    return Rgba8{std::uint8_t(rgb >> 24), std::uint8_t(rgb >> 16), std::uint8_t(rgb >> 8), std::uint8_t(rgb)};
}

std::optional<Rgba8> hexColor(std::string_view value) {
    const auto size = value.size();
    if (size != 3 && size != 4 && size != 6 && size != 8) return {};
    std::uint32_t rgb{};
    const auto parsed = std::from_chars(value.data(), value.data() + size, rgb, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + size) return {};
    return hexChannels(rgb, size);
}

bool colorComponent(Reader& input, std::uint8_t& component, bool alpha) {
    float value{};
    if (!input.number(value)) return false;
    if (input.take('%')) value *= 2.55f;
    else if (alpha) value *= 255;
    component = byte(value);
    return true;
}

bool rgbChannels(Reader& input, Rgba8& color) {
    return colorComponent(input, color.r, false) && colorComponent(input, color.g, false) &&
           colorComponent(input, color.b, false);
}

bool alphaChannel(Reader& input, Rgba8& color, bool hasAlpha, bool slash) {
    if (!hasAlpha && !slash) return true;
    return colorComponent(input, color.a, true);
}

std::optional<Rgba8> rgbColor(std::string_view value) {
    const bool hasAlpha = value.starts_with("rgba(");
    Reader input{value.substr(hasAlpha ? 5 : 4)};
    Rgba8 color{0, 0, 0, 255};
    if (!rgbChannels(input, color)) return {};
    input.spaces();
    const bool slash = input.take('/');
    if (!alphaChannel(input, color, hasAlpha, slash)) return {};
    input.spaces();
    if (!input.take(')') || !trim(input.text).empty()) return {};
    return color;
}

std::optional<Rgba8> parseColor(std::string_view value) {
    value = trim(value);
    if (value.starts_with('#')) return hexColor(value.substr(1));
    if (value.starts_with("rgb(") || value.starts_with("rgba(")) return rgbColor(value);
    constexpr std::pair<std::string_view, std::uint32_t> colors[]{
        {"transparent", 0}, {"black", 0xff000000}, {"white", 0xffffffff}, {"red", 0xff0000ff},
        {"lime", 0xff00ff00}, {"green", 0xff008000}, {"blue", 0xffff0000}, {"yellow", 0xff00ffff},
        {"gray", 0xff808080}, {"grey", 0xff808080}, {"silver", 0xffc0c0c0}, {"orange", 0xff00a5ff},
        {"magenta", 0xffff00ff}, {"fuchsia", 0xffff00ff}, {"cyan", 0xffffff00}, {"aqua", 0xffffff00},
        {"navy", 0xff800000}, {"purple", 0xff800080}, {"teal", 0xff808000}, {"maroon", 0xff000080},
        {"olive", 0xff008080}, {"rebeccapurple", 0xff993366}, {"pink", 0xffcbc0ff},
    };
    for (const auto& [name, packed] : colors) {
        if (name == value) return Rgba8::unpack(packed);
    }
    return {};
}

struct Paint {
    Rgba8 color;
    std::string_view gradient;
    bool currentColor{};
};

Paint readPaint(std::string_view value, Paint inherited) {
    value = trim(value);
    if (value == "none") return {};
    if (value == "currentColor") return {{}, {}, true};
    if (value.starts_with("url(#") && value.ends_with(')')) return {{}, value.substr(5, value.size() - 6), false};
    if (auto color = parseColor(value)) return {*color, {}, false};
    return inherited;
}

float opacity(std::string_view value, float fallback = 1) {
    return std::clamp(scalar(value, fallback), 0.0f, 1.0f);
}

LineJoin readJoin(std::string_view value, LineJoin fallback) {
    if (value == "round") return LineJoin::Round;
    if (value == "bevel") return LineJoin::Bevel;
    if (value == "miter") return LineJoin::Miter;
    return fallback;
}

LineCap readCap(std::string_view value, LineCap fallback) {
    if (value == "round") return LineCap::Round;
    if (value == "square") return LineCap::Square;
    if (value == "butt") return LineCap::Butt;
    return fallback;
}

std::vector<float> dashList(std::string_view text) {
    Reader reader{text};
    std::vector<float> list;
    float v;
    while (reader.number(v)) {
        if (v < 0 || list.size() >= 256) return {};
        list.push_back(v);
    }
    return list;
}

struct ClipRef {
    std::string_view id;
    Matrix matrix;
};

struct Style {
    std::vector<float> dashes;
    std::vector<ClipRef> clips;
    float dashOffset{};
    bool evenOdd{}, clipOdd{};
    Paint fill{{0, 0, 0, 255}, {}, false}, stroke{};
    Rgba8 color{0, 0, 0, 255};
    PathStroke pen{1, LineJoin::Miter, LineCap::Butt, 4};
    float alpha{1}, fillAlpha{1}, strokeAlpha{1};

    void update(const Tag& tag);
};

void Style::update(const Tag& tag) {
    if (auto rule = tag.property("fill-rule"); !rule.empty()) evenOdd = rule == "evenodd";
    if (auto rule = tag.property("clip-rule"); !rule.empty()) clipOdd = rule == "evenodd";
    if (auto d = tag.property("stroke-dasharray"); !d.empty()) dashes = dashList(d);
    dashOffset = scalar(tag.property("stroke-dashoffset"), dashOffset);
    fill = readPaint(tag.property("fill"), fill);
    stroke = readPaint(tag.property("stroke"), stroke);
    if (auto parsed = parseColor(tag.property("color"))) color = *parsed;
    pen.width = std::max(0.0f, scalar(tag.property("stroke-width"), pen.width));
    pen.miterLimit = std::max(1.0f, scalar(tag.property("stroke-miterlimit"), pen.miterLimit));
    pen.join = readJoin(tag.property("stroke-linejoin"), pen.join);
    pen.cap = readCap(tag.property("stroke-linecap"), pen.cap);
    alpha *= opacity(tag.property("opacity"));
    fillAlpha = opacity(tag.property("fill-opacity"), fillAlpha);
    strokeAlpha = opacity(tag.property("stroke-opacity"), strokeAlpha);
}

bool pointList(PathBuilder& builder, const Tag& tag) {
    Reader input{trim(tag.get("points"))};
    if (input.text.empty()) return true;
    builder.path.emplace_back();
    while (!input.text.empty()) {
        Vec2 point;
        if (!input.point(point) || !builder.add(point)) return false;
        input.spaces();
    }
    return tag.name == "polygon" ? builder.close() : true;
}

std::vector<Vec2> rectanglePoints(RectF box, float rx, float ry, float tolerance) {
    if (!(rx > 0 && ry > 0)) return {{box.x, box.y}, {box.right(), box.y},
                                     {box.right(), box.bottom()}, {box.x, box.bottom()}};
    const Vec2 centers[]{{box.right() - rx, box.y + ry}, {box.right() - rx, box.bottom() - ry},
                         {box.x + rx, box.bottom() - ry}, {box.x + rx, box.y + ry}};
    const auto count = arcSteps(pi * 0.5f, std::max(rx, ry), tolerance);
    std::vector<Vec2> points;
    for (unsigned arc = 0; arc < 4; ++arc) {
        const Ellipse ellipse{centers[arc], {rx, 0}, {0, ry}};
        for (unsigned i = 0; i <= count; ++i)
            points.push_back(ellipse.at((float(arc) - 1 + float(i) / count) * (pi * 0.5f)));
    }
    return points;
}

bool setContour(PathBuilder& builder, std::vector<Vec2> points, bool closed) {
    if (points.size() > builder.remaining) return false;
    builder.remaining -= points.size();
    builder.path.push_back({std::move(points), closed});
    return true;
}

bool rectangle(PathBuilder& builder, const Tag& tag) {
    const RectF box{tag.number("x"), tag.number("y"), tag.number("width"), tag.number("height")};
    if (box.empty()) return true;
    const float baseX = tag.number("rx", tag.number("ry")), baseY = tag.number("ry", baseX);
    const float rx = std::clamp(baseX, 0.0f, box.width * 0.5f);
    const float ry = std::clamp(baseY, 0.0f, box.height * 0.5f);
    return setContour(builder, rectanglePoints(box, rx, ry, builder.tolerance), true);
}

bool ellipse(PathBuilder& builder, const Tag& tag) {
    const float r = tag.number("r");
    const float rx = tag.number("rx", r), ry = tag.number("ry", r);
    if (!(rx > 0 && ry > 0)) return true;
    const Ellipse ellipse{{tag.number("cx"), tag.number("cy")}, {rx, 0}, {0, ry}};
    return setContour(builder, ellipsePoints(ellipse, std::max(rx, ry), builder.tolerance), true);
}

bool geometry(PathBuilder& builder, const Tag& tag) {
    if (tag.name == "path") return parsePath(tag.get("d"), builder);
    if (tag.name == "rect") return rectangle(builder, tag);
    if (tag.name == "circle" || tag.name == "ellipse") return ellipse(builder, tag);
    if (tag.name == "line") return setContour(builder, {{tag.number("x1"), tag.number("y1")},
                                                         {tag.number("x2"), tag.number("y2")}}, false);
    return pointList(builder, tag);
}

bool shapeTag(std::string_view name) {
    constexpr std::string_view names[]{"path", "rect", "circle", "ellipse", "line", "polygon", "polyline"};
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

using Stop = GradientStop;

struct GradientLength {
    float value{};
    bool percent{};

    float inUserSpace(float start, float extent) const { return percent ? start + value * extent : value; }
};

GradientLength gradientLength(std::string_view value, float fallback) {
    if (value.empty()) return {fallback, true};
    return {scalar(value, fallback), trim(value).ends_with('%')};
}

using Spread = SpreadMode;

struct Gradient {
    std::string_view id;
    GradientLength x1, y1, x2, y2;
    Matrix transform;
    bool userSpace{}, radial{};
    Spread spread{};
    std::vector<Stop> stops;

    bool read(const Tag& tag);
    bool addStop(const Tag& tag, Rgba8 current);
};

bool Gradient::read(const Tag& tag) {
    id = tag.get("id");
    x1 = gradientLength(tag.get("x1"), 0);
    y1 = gradientLength(tag.get("y1"), 0);
    x2 = gradientLength(tag.get("x2"), 1);
    y2 = gradientLength(tag.get("y2"), 0);
    radial = tag.name == "radialGradient";
    if (radial) {
        x1 = gradientLength(tag.get("cx"), 0.5f);
        y1 = gradientLength(tag.get("cy"), 0.5f);
        x2 = gradientLength(tag.get("r"), 0.5f);
    }
    userSpace = tag.get("gradientUnits") == "userSpaceOnUse";
    if (tag.get("spreadMethod") == "reflect") spread = Spread::Reflect;
    if (tag.get("spreadMethod") == "repeat") spread = Spread::Repeat;
    return parseTransform(tag.get("gradientTransform"), transform);
}

bool Gradient::addStop(const Tag& tag, Rgba8 current) {
    if (stops.size() == 256) return false;
    const auto property = tag.property("stop-color");
    auto color = property == "currentColor" ? current : parseColor(property).value_or(Rgba8{0, 0, 0, 255});
    color.a = byte(color.a * opacity(tag.property("stop-opacity")));
    const auto offset = std::max(stops.empty() ? 0.0f : stops.back().offset, opacity(tag.get("offset"), 0));
    stops.push_back({offset, color});
    return true;
}

struct Shape {
    std::vector<PathContour> path;
    Style style;
    Matrix transform;

    RectF bounds() const;
};

RectF Shape::bounds() const {
    float x0 = maxCoordinate, y0 = maxCoordinate, x1 = -maxCoordinate, y1 = -maxCoordinate;
    for (const auto& contour : path) {
        for (const auto p : contour.points) {
            x0 = std::min(x0, p.x);
            y0 = std::min(y0, p.y);
            x1 = std::max(x1, p.x);
            y1 = std::max(y1, p.y);
        }
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

Matrix viewTransform(RectF view, unsigned width, unsigned height, std::string_view aspect) {
    const float sx = width / view.width, sy = height / view.height;
    if (aspect == "none") return {sx, 0, 0, sy, -view.x * sx, -view.y * sy};
    const float k = aspect.ends_with("slice") ? std::max(sx, sy) : std::min(sx, sy);
    float x = (width - view.width * k) * 0.5f, y = (height - view.height * k) * 0.5f;
    if (aspect.starts_with("xMin")) x = 0;
    if (aspect.starts_with("xMax")) x *= 2;
    if (aspect.find("YMin") != std::string_view::npos) y = 0;
    if (aspect.find("YMax") != std::string_view::npos) y *= 2;
    return {k, 0, 0, k, x - view.x * k, y - view.y * k};
}

bool readViewBox(std::string_view value, RectF& view) {
    if (value.empty()) return true;
    Reader input{value};
    if (!input.number(view.x) || !input.number(view.y) ||
        !input.number(view.width) || !input.number(view.height)) return false;
    return !view.empty() && trim(input.text).empty();
}

struct Frame {
    std::string_view tag;
    Style style;
    Matrix transform;
    std::optional<std::size_t> gradient;
    bool hidden{};
    std::string_view clipId;

    bool update(const Tag& element);
};

bool Frame::update(const Tag& element) {
    tag = element.name;
    style.update(element);
    hidden = hidden || element.property("display") == "none";
    Matrix local;
    if (!parseTransform(element.get("transform"), local)) return false;
    if (tag == "clipPath") transform = {};
    transform = transform * local;
    auto ref = readPaint(element.property("clip-path"), {}).gradient;
    if (!ref.empty()) style.clips.push_back({ref, transform});
    return validPoint({transform.x, transform.y}) && transform.scale() <= maxCoordinate;
}

struct Brush;
struct Svg {
    unsigned width, height;
    RectF view;
    bool root{};
    std::size_t pointsRemaining = maxPoints * 2;
    std::vector<Frame> stack;
    std::vector<Shape> shapes;
    std::vector<std::pair<std::string_view, Shape>> clips;
    std::vector<std::string_view> declaredClipIds;
    std::vector<Gradient> gradients;

    Svg(unsigned w, unsigned h) : width(w), height(h) {}
    bool parse(std::string_view xml);
    bool markup(Reader& input);
    bool element(const Tag& tag);
    bool close(std::string_view name);
    bool declareClip(const Tag& tag, Frame& frame);
    bool enter(const Tag& tag, Frame& frame);
    bool openRoot(const Tag& tag, Frame& frame);
    bool shape(const Tag& tag, const Frame& frame);
    bool paint(Image& image) const;
    bool paintShape(Image&, Budget&, const Shape&, Brush, float, PathStroke) const;
    bool clipEdges(Edges&, const Style&, Budget&) const;
};

bool Svg::openRoot(const Tag& tag, Frame& frame) {
    if (root || tag.name != "svg") return false;
    view = {0, 0, tag.number("width", float(width)), tag.number("height", float(height))};
    if (!readViewBox(tag.get("viewBox"), view) || view.empty()) return false;
    frame.transform = viewTransform(view, width, height, trim(tag.get("preserveAspectRatio")));
    root = true;
    return true;
}

bool Svg::shape(const Tag& tag, const Frame& frame) {
    Shape shape{{}, frame.style, frame.transform};
    const auto capacity = std::min(maxPoints, pointsRemaining);
    PathBuilder builder{shape.path, 0.12f / std::max(frame.transform.scale(), 0.001f), capacity};
    if (!geometry(builder, tag)) return false;
    pointsRemaining -= capacity - builder.remaining;
    if (!frame.clipId.empty()) {
        if (clips.size() >= 256) return false;
        clips.emplace_back(frame.clipId, std::move(shape));
    } else if (!shape.path.empty())
        shapes.push_back(std::move(shape));
    return true;
}

bool containerTag(std::string_view name) { return name == "svg" || name == "g" || name == "a"; }

bool Svg::declareClip(const Tag& tag, Frame& frame) {
    frame.clipId = tag.get("id");
    frame.hidden = frame.clipId.empty();
    if (frame.clipId.empty()) return true;
    if (std::ranges::find(declaredClipIds, frame.clipId) != declaredClipIds.end()) return true;
    if (declaredClipIds.size() >= 256) return false;
    declaredClipIds.push_back(frame.clipId);
    return true;
}

bool Svg::enter(const Tag& tag, Frame& frame) {
    if (tag.name == "clipPath") return declareClip(tag, frame);
    if (tag.name == "linearGradient" || tag.name == "radialGradient") {
        if (gradients.size() == 256) return false;
        frame.gradient = gradients.size();
        frame.hidden = true;
        return gradients.emplace_back().read(tag);
    }
    if (tag.name == "stop" && frame.gradient) return gradients[*frame.gradient].addStop(tag, frame.style.color);
    if (frame.hidden) return true;
    if (shapeTag(tag.name)) return shape(tag, frame);
    frame.hidden = !containerTag(tag.name);
    return true;
}

bool Svg::close(std::string_view name) {
    if (stack.empty() || name != stack.back().tag) return false;
    stack.pop_back();
    return true;
}

bool Svg::element(const Tag& tag) {
    if (tag.closing) return close(tag.name);
    if (stack.size() >= 64) return false;
    auto frame = stack.empty() ? Frame{} : stack.back();
    if (stack.empty() && !openRoot(tag, frame)) return false;
    if (!frame.update(tag) || !enter(tag, frame)) return false;
    if (!tag.selfClosing) stack.push_back(frame);
    return true;
}

bool Svg::markup(Reader& input) {
    if (input.text.starts_with("!--")) return skipMarkup(input, "-->");
    if (input.take('?')) return skipMarkup(input, "?>");
    Tag tag;
    return readTag(input, tag) && element(tag);
}

bool Svg::parse(std::string_view xml) {
    if (xml.starts_with("\xef\xbb\xbf")) xml.remove_prefix(3);
    Reader input{xml};
    while (!input.text.empty()) {
        const auto start = input.text.find('<');
        if (start == std::string_view::npos) break;
        input.text.remove_prefix(start + 1);
        if (!markup(input)) return false;
    }
    return root && stack.empty();
}

Rgba8 sampleStops(std::span<const Stop> stops, float t) {
    if (stops.empty() || !std::isfinite(t)) return {};
    const auto next = std::upper_bound(stops.begin(), stops.end(), t,
                                       [](float value, const Stop& stop) { return value < stop.offset; });
    if (next == stops.begin()) return next->color;
    if (next == stops.end()) return stops.back().color;
    const auto& a = *(next - 1);
    const float mix = (t - a.offset) / (next->offset - a.offset);
    return {byte(std::lerp(a.color.r, next->color.r, mix)), byte(std::lerp(a.color.g, next->color.g, mix)),
            byte(std::lerp(a.color.b, next->color.b, mix)), byte(std::lerp(a.color.a, next->color.a, mix))};
}

float spreadOffset(float t, Spread spread) {
    if (spread == Spread::Repeat) return t - std::floor(t);
    if (spread == Spread::Reflect) {
        const float period = t - std::floor(t * 0.5f) * 2;
        return 1 - std::abs(period - 1);
    }
    return t;
}

struct Brush {
    Rgba8 color;
    const Gradient* gradient{};
    Matrix inverse;
    Vec2 start{}, axis{};

    Rgba8 at(Vec2 point) const {
        if (!gradient) return color;
        const auto delta = inverse.map(point) - start;
        const auto t = gradient->radial ? length(delta) * axis.x : dot(delta, axis);
        return sampleStops(gradient->stops, spreadOffset(t, gradient->spread));
    }
};

Brush gradientBrush(const Gradient& gradient, Matrix transform, RectF bounds, RectF view) {
    Vec2 start{gradient.x1.value, gradient.y1.value}, end{gradient.x2.value, gradient.y2.value};
    if (gradient.userSpace) {
        start = {gradient.x1.inUserSpace(view.x, view.width), gradient.y1.inUserSpace(view.y, view.height)};
        end = {gradient.x2.inUserSpace(view.x, view.width), gradient.y2.inUserSpace(view.y, view.height)};
    } else {
        transform = transform * Matrix{bounds.width, 0, 0, bounds.height, bounds.x, bounds.y};
    }
    if (gradient.radial) {
        const float diagonal = std::hypot(view.width, view.height) / std::sqrt(2.f);
        float radius = gradient.userSpace ? gradient.x2.inUserSpace(0, diagonal) : gradient.x2.value;
        end = start + Vec2{std::max(0.f, radius), 0};
    }
    const auto delta = end - start;
    const float squared = dot(delta, delta);
    if (squared == 0) return {sampleStops(gradient.stops, 1), nullptr, {}, {}, {}};
    if (auto inverse = (transform * gradient.transform).inverse())
        return {{}, &gradient, *inverse, start, delta * (1 / squared)};
    return {};
}

Brush makeBrush(Paint paint, const Shape& shape, std::span<const Gradient> gradients, RectF view) {
    if (paint.gradient.empty()) {
        Brush brush{};
        brush.color = paint.currentColor ? shape.style.color : paint.color;
        return brush;
    }
    for (const auto& gradient : gradients) {
        if (gradient.id == paint.gradient) return gradientBrush(gradient, shape.transform, shape.bounds(), view);
    }
    return {};
}

void composite(std::uint8_t* pixel, Rgba8 color, std::uint8_t coverage) {
    color.a = Rgba8::multiply(color.a, coverage);
    color = color.premultiply();
    const auto a = std::uint8_t(255 - color.a);
    pixel[0] = std::uint8_t(color.r + Rgba8::multiply(pixel[0], a));
    pixel[1] = std::uint8_t(color.g + Rgba8::multiply(pixel[1], a));
    pixel[2] = std::uint8_t(color.b + Rgba8::multiply(pixel[2], a));
    pixel[3] = std::uint8_t(color.a + Rgba8::multiply(pixel[3], a));
}

void paintRow(Image& image, unsigned y, std::span<const double> row, const Brush& brush, float alpha) {
    auto* first = image.pixels.data() + std::size_t(y) * image.width * 4;
    for (unsigned x = 0; x < row.size(); ++x) {
        const auto coverage = coverageByte(row[x] * alpha);
        if (coverage != 0) composite(first + x * 4, brush.at({x + 0.5f, y + 0.5f}), coverage);
    }
}

bool Svg::clipEdges(Edges& edges, const Style& style, Budget& budget) const {
    for (const auto& ref : style.clips) {
        if (std::ranges::find(declaredClipIds, ref.id) == declaredClipIds.end()) continue;
        if (++edges.group >= edges.evenOdd.size()) return false;
        for (const auto& [id, clip] : clips) {
            if (id != ref.id) continue;
            edges.evenOdd[edges.group] = clip.style.clipOdd;
            const auto before = edges.list.size();
            if (!buildEdges(edges, clip.path, ref.matrix * clip.transform, {})) return false;
            if (!budget.spend(edges.list.size() - before)) return false;
        }
    }
    return true;
}

bool Svg::paintShape(Image& image, Budget& budget, const Shape& shape, Brush brush, float alpha,
                     PathStroke stroke) const {
    if (alpha <= 0 || (!brush.gradient && brush.color.a == 0)) return true;
    Edges edges;
    edges.evenOdd[0] = stroke.width == 0 && shape.style.evenOdd;
    if (!strokeEdges(edges, shape.path, shape.transform, stroke, shape.style.dashes, shape.style.dashOffset))
        return false;
    if (!clipEdges(edges, shape.style, budget)) return false;
    return rasterize(edges, image.width, image.height, budget, [&](unsigned y, std::span<const double> row) {
        paintRow(image, y, row, brush, alpha);
    });
}

bool Svg::paint(Image& image) const {
    Budget budget;
    for (const auto& shape : shapes) {
        const auto& style = shape.style;
        const auto fill = makeBrush(style.fill, shape, gradients, view);
        if (!paintShape(image, budget, shape, fill, style.alpha * style.fillAlpha, {})) return false;
        if (style.pen.width > 0) {
            const auto stroke = makeBrush(style.stroke, shape, gradients, view);
            if (!paintShape(image, budget, shape, stroke, style.alpha * style.strokeAlpha, style.pen)) return false;
        }
    }
    return true;
}

void straighten(Image& image) {
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        auto* pixel = image.pixels.data() + i;
        const auto color = Rgba8{pixel[0], pixel[1], pixel[2], pixel[3]}.unpremultiply();
        pixel[0] = color.r;
        pixel[1] = color.g;
        pixel[2] = color.b;
    }
}

bool appendVerb(PathBuilder& builder, PathVerb verb, std::span<const Vec2> p) {
    const auto from = builder.current;
    if (verb == PathVerb::Move) return builder.move(p[0]);
    if (verb == PathVerb::Close) return builder.close();
    if (builder.path.empty() || builder.path.back().closed) {
        if (!builder.move(from)) return false;
    }
    if (verb == PathVerb::Line) return builder.add(p[0]);
    if (verb == PathVerb::Quad) {
        return builder.cubic({from, from + (p[0] - from) * (2.f / 3), p[1] + (p[0] - p[1]) * (2.f / 3), p[1]});
    }
    return builder.cubic({from, p[0], p[1], p[2]});
}

bool flatten(const VectorPathData& data, PathBuilder& builder) {
    std::span<const Vec2> points = data.points;
    constexpr unsigned arity[] = {1, 1, 2, 3, 0};
    for (auto verb : data.verbs) {
        const auto index = unsigned(verb);
        if (index >= std::size(arity) || points.size() < arity[index]) return false;
        if (!appendVerb(builder, verb, points)) return false;
        points = points.subspan(arity[index]);
    }
    return points.empty();
}

Matrix localMatrix(const VectorCommand& cmd, RectF tile) {
    auto t = cmd.transform;
    return {t.a, t.b, t.c, t.d, t.e - tile.x, t.f - tile.y};
}

bool commandEdges(Edges& edges, const VectorCommand& cmd, RectF tile) {
    const auto matrix = localMatrix(cmd, tile);
    if (!(matrix.scale() <= maxCoordinate)) return false;
    std::vector<PathContour> path;
    PathBuilder builder{path, 0.1f / std::max(matrix.scale(), 0.001f)};
    if (!flatten(cmd.path, builder)) return false;
    PathStroke pen;
    const auto& style = cmd.stroke;
    if (cmd.kind == VectorCmdKind::StrokePath) {
        if (!(style.width > 0 && style.width <= maxCoordinate)) return false;
        pen = {style.width, style.join, style.cap, style.miterLimit};
    }
    edges.evenOdd[edges.group] = cmd.fillRule == FillRule::EvenOdd;
    return strokeEdges(edges, path, matrix, pen, style.dashes, style.dashOffset);
}

Rgba8 samplePaint(const VectorPaint& paint, Vec2 p) {
    const Vec2 delta{p.x - paint.x0, p.y - paint.y0};
    const Vec2 axis{paint.x1 - paint.x0, paint.y1 - paint.y0};
    float t = 1;
    if (paint.kind == PaintKind::LinearGradient) {
        const float squared = dot(axis, axis);
        if (squared > 0) t = dot(delta, axis) / squared;
    } else if (paint.r1 != paint.r0) {
        t = (length(delta) - paint.r0) / (paint.r1 - paint.r0);
    }
    return sampleStops(paint.stops, spreadOffset(t, paint.spread));
}

bool tileGeometry(Edges& edges, const VectorCommand& cmd, std::span<const VectorCommand> clips, RectF tile) {
    if (clips.size() >= edges.evenOdd.size() || !commandEdges(edges, cmd, tile)) return false;
    for (const auto& clip : clips) {
        ++edges.group;
        if (!commandEdges(edges, clip, tile)) return false;
    }
    return true;
}

bool validVectorTile(const std::optional<Matrix>& inverse, RectF tile) {
    if (!inverse || tile.empty()) return false;
    return tile.width <= 256 && tile.height <= 256;
}

void paintVectorPixel(const VectorCommand& cmd, const Matrix& inverse, bool solid, unsigned w,
                      unsigned x, unsigned y, std::uint8_t coverage,
                      std::vector<std::uint8_t>& pixels) {
    if (solid) {
        pixels[y * w + x] = coverage;
        return;
    }
    composite(pixels.data() + 4 * (y * w + x),
              samplePaint(cmd.paint, inverse.map({x + 0.5f, y + 0.5f})), coverage);
}

} // namespace

bool detail::vectorTile(const VectorCommand& cmd, std::span<const VectorCommand> clips, RectF tile,
                        std::vector<std::uint8_t>& pixels) {
    Edges edges;
    if (!tileGeometry(edges, cmd, clips, tile)) return false;
    const auto inverse = localMatrix(cmd, tile).inverse();
    if (!validVectorTile(inverse, tile)) return false;
    const auto w = unsigned(tile.width), h = unsigned(tile.height);
    const bool solid = cmd.paint.kind == PaintKind::Solid;
    pixels.assign(w * h * (solid ? 1 : 4), 0);
    Budget budget;
    return rasterize(edges, w, h, budget, [&](unsigned y, std::span<const double> row) {
        for (unsigned x = 0; x < w; ++x) {
            const auto coverage = coverageByte(row[x]);
            if (!coverage) continue;
            paintVectorPixel(cmd, *inverse, solid, w, x, y, coverage, pixels);
        }
    });
}

std::optional<MaskImage> rasterizePathMask(std::span<const PathContour> path,
                                          unsigned width, unsigned height, PathStroke stroke) {
    if (!validViewport(width, height) || !(stroke.width >= 0 && stroke.width <= maxCoordinate)) return {};
    Edges edges;
    if (!buildEdges(edges, path, {}, stroke)) return {};
    MaskImage image{width, height, std::vector<std::uint8_t>(std::size_t(width) * height)};
    Budget budget;
    const bool ok = rasterize(edges, width, height, budget, [&](unsigned y, std::span<const double> row) {
        std::transform(row.begin(), row.end(), image.pixels.begin() + std::size_t(y) * width, coverageByte);
    });
    if (!ok) return {};
    return image;
}

std::optional<Image> rasterizeSvg(std::string_view input, unsigned width, unsigned height) {
    if (!validViewport(width, height) || input.size() > maxSvgBytes) return {};
    Svg svg(width, height);
    if (!svg.parse(input)) return {};

    Image image{width, height, std::vector<std::uint8_t>(std::size_t(width) * height * 4)};
    if (!svg.paint(image)) return {};
    straighten(image);
    return image;
}

std::optional<MaskImage> rasterizeSvgMask(std::string_view input, unsigned width, unsigned height) {
    auto rgba = rasterizeSvg(input, width, height);
    if (!rgba) return {};
    const std::size_t count = std::size_t(rgba->width) * rgba->height;
    MaskImage mask{rgba->width, rgba->height, std::vector<std::uint8_t>(count)};
    for (std::size_t i = 0; i < count; ++i) mask.pixels[i] = rgba->pixels[i * 4 + 3];
    return mask;
}

} // namespace nuski::gfx
