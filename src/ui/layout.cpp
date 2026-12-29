// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/layout.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <span>
#include <stdexcept>
#include <utility>

namespace nuski::ui {
namespace {
struct Axes {
    bool row;
    float main(SizeF s) const { return row ? s.width : s.height; }
    float cross(SizeF s) const { return row ? s.height : s.width; }
    SizeF size(float m, float c) const { return row ? SizeF{m, c} : SizeF{c, m}; }
    RectF place(RectF b, float m, float c, float len, float depth) const {
        if (row) return {b.x + m, b.y + c, len, depth};
        return {b.x + c, b.y + m, depth, len};
    }
};

gfx::EdgeInsets effectiveInsets(const FlexBox& box) {
    auto i = box.insets;
    if (i.left != 0.f || i.top != 0.f || i.right != 0.f || i.bottom != 0.f) return i;
    return {box.padding, box.padding, box.padding, box.padding};
}

RectF insetBox(RectF b, gfx::EdgeInsets i) {
    return {b.x + i.left, b.y + i.top,
            std::max(0.f, b.width - i.left - i.right),
            std::max(0.f, b.height - i.top - i.bottom)};
}

float clampAxis(float value, float low, float high) {
    float lo = low > 0.f ? low : 0.f;
    float hi = high >= lo ? high : lo;
    return std::min(hi, std::max(lo, value));
}

float sanitizeNonNeg(float value) noexcept {
    return std::isfinite(value) && value > 0.f ? value : 0.f;
}

float clampSafe(float value, float lo, float hi) noexcept {
    if (!std::isfinite(lo)) lo = 0.f;
    if (!std::isfinite(hi) || hi < lo) return lo;
    if (!std::isfinite(value)) return lo;
    return std::clamp(value, lo, hi);
}

float cellMin(const detail::FlexCell& cell, Axes axes) {
    float v = axes.main(cell.item->minSize);
    return v > 0.f ? v : 0.f;
}

float cellMax(const detail::FlexCell& cell, Axes axes) {
    float lo = cellMin(cell, axes);
    float hi = axes.main(cell.item->maxSize);
    return hi >= lo ? hi : lo;
}

void appendFlexCell(detail::FlexScratchFrame& frame, detail::FlexCell cell, float gap, bool wrap,
                    float availMain) {
    const bool startLine =
        frame.lines.empty() || (wrap && frame.lines.back().length + gap + cell.length > availMain);
    if (startLine) {
        frame.lines.push_back({frame.cells.size(), 0, 0.f, 0.f});
    }
    auto& line = frame.lines.back();
    if (line.count > 0) line.length += gap;
    frame.cells.push_back(cell);
    ++line.count;
    line.length += cell.length;
    line.depth = std::max(line.depth, cell.depth);
}

void buildLines(const FlexBox& box, Axes axes, SizeF space, detail::FlexScratchFrame& frame) {
    frame.reset();
    const float availMain = axes.main(space);
    for (auto& child : box.children()) {
        if (!child->visible) continue;
        auto s = child->measureCached(space.width, space.height);
        s.width = sanitizeNonNeg(s.width);
        s.height = sanitizeNonNeg(s.height);
        appendFlexCell(frame, {child.get(), axes.main(s), axes.cross(s)}, box.gap, box.wrap, availMain);
    }
}

template <bool Grow>
float flexDistributionFactor(const detail::FlexCell& cell) noexcept {
    if constexpr (Grow) {
        return cell.item->flexGrow;
    } else {
        return cell.item->flexShrink;
    }
}

template <bool Grow>
float flexDistributionLimit(const detail::FlexCell& cell, Axes axes) {
    if constexpr (Grow) {
        return cellMax(cell, axes);
    } else {
        return cellMin(cell, axes);
    }
}

template <bool Grow>
bool atFlexDistributionLimit(const detail::FlexCell& cell, Axes axes) {
    const float limit = flexDistributionLimit<Grow>(cell, axes);
    if constexpr (Grow) {
        return cell.length >= limit;
    } else {
        return cell.length <= limit;
    }
}

template <bool Grow>
float activeDistributionWeight(std::span<detail::FlexCell> cells,
                               std::vector<std::uint8_t>& frozen, Axes axes) {
    float weight = 0.f;
    for (size_t i = 0; i < cells.size(); ++i) {
        const auto& cell = cells[i];
        const float factor = flexDistributionFactor<Grow>(cell);
        if (frozen[i] || factor <= 0.f || atFlexDistributionLimit<Grow>(cell, axes)) {
            frozen[i] = 1;
        } else if constexpr (Grow) {
            weight += factor;
        } else {
            weight += factor * cell.length;
        }
    }
    return weight;
}

template <bool Grow>
float distributionDelta(const detail::FlexCell& cell, float amount, float weight) {
    if constexpr (Grow) {
        return amount * cell.item->flexGrow / weight;
    } else {
        return amount * cell.item->flexShrink * cell.length / weight;
    }
}

template <bool Grow>
bool reachesDistributionLimit(const detail::FlexCell& cell, float limit, float delta) {
    if constexpr (Grow) {
        return cell.length + delta >= limit;
    } else {
        return cell.length - delta <= limit;
    }
}

template <bool Grow>
float clampToDistributionLimit(detail::FlexCell& cell, float limit) {
    float used = 0.f;
    if constexpr (Grow) {
        used = limit - cell.length;
    } else {
        used = cell.length - limit;
    }
    cell.length = limit;
    return used;
}

template <bool Grow>
void applyDistributionDelta(detail::FlexCell& cell, float delta) {
    if constexpr (Grow) {
        cell.length += delta;
    } else {
        cell.length -= delta;
    }
}

struct DistributionPass {
    float used{};
    bool clamped{};
};

template <bool Grow>
DistributionPass distributePass(std::span<detail::FlexCell> cells,
                                std::vector<std::uint8_t>& frozen, Axes axes,
                                float amount, float weight) {
    DistributionPass pass;
    for (size_t i = 0; i < cells.size(); ++i) {
        if (frozen[i]) continue;
        auto& cell = cells[i];
        const float limit = flexDistributionLimit<Grow>(cell, axes);
        const float delta = distributionDelta<Grow>(cell, amount, weight);
        if (reachesDistributionLimit<Grow>(cell, limit, delta)) {
            pass.used += clampToDistributionLimit<Grow>(cell, limit);
            frozen[i] = 1;
            pass.clamped = true;
        } else {
            applyDistributionDelta<Grow>(cell, delta);
            pass.used += delta;
        }
    }
    return pass;
}

template <bool Grow>
float distributeAmount(detail::FlexScratchFrame& frame, detail::FlexLine& line, float amount,
                       Axes axes) {
    if (!std::isfinite(amount) || amount <= 0.f) return 0.f;
    auto cells = std::span<detail::FlexCell>(frame.cells).subspan(line.first, line.count);
    frame.frozen.assign(line.count, 0);
    while (amount > 0.f) {
        const float weight = activeDistributionWeight<Grow>(cells, frame.frozen, axes);
        if (!std::isfinite(weight) || weight <= 0.f) return amount;
        const auto pass = distributePass<Grow>(cells, frame.frozen, axes, amount, weight);
        if (!pass.clamped) return 0.f;
        amount = std::max(0.f, amount - pass.used);
    }
    return 0.f;
}

float distributeGrow(detail::FlexScratchFrame& frame, detail::FlexLine& line, float extra, Axes axes) {
    return distributeAmount<true>(frame, line, extra, axes);
}

void distributeShrink(detail::FlexScratchFrame& frame, detail::FlexLine& line, float deficit, Axes axes) {
    (void)distributeAmount<false>(frame, line, deficit, axes);
}

float distribute(detail::FlexScratchFrame& frame, detail::FlexLine& line, float extra, Axes axes) {
    if (extra > 0.f) return distributeGrow(frame, line, extra, axes);
    if (extra < 0.f) distributeShrink(frame, line, -extra, axes);
    return 0.f;
}

float offset(Align align, float space) {
    if (align == Align::End) return space;
    return align == Align::Center ? space / 2 : 0;
}

void arrangeLine(const FlexBox& box, detail::FlexScratchFrame& frame, detail::FlexLine& line, RectF b,
                 float cross, Axes axes) {
    float free = distribute(frame, line, axes.main({b.width, b.height}) - line.length, axes);
    float gap = box.gap, cursor = 0;
    if (box.justify == Justify::SpaceBetween && line.count > 1) gap += free / (line.count - 1);
    if (box.justify == Justify::Center) cursor = free / 2;
    if (box.justify == Justify::End) cursor = free;
    for (size_t i = 0; i < line.count; ++i) {
        const auto& cell = frame.cells[line.first + i];
        float depth = box.align == Align::Stretch ? line.depth : std::min(line.depth, cell.depth);
        depth = clampAxis(depth, axes.cross(cell.item->minSize), axes.cross(cell.item->maxSize));
        float start = cross + offset(box.align, line.depth - depth);
        cell.item->arrange(axes.place(b, cursor, start, cell.length, depth));
        cursor += cell.length + gap;
    }
}

float total(const std::vector<float>& tracks, float gap) {
    if (tracks.empty()) return 0;
    return std::accumulate(tracks.begin(), tracks.end(), gap * float(tracks.size() - 1));
}

bool isDotToken(std::string_view token) noexcept {
    if (token.empty()) return true;
    for (char ch : token) {
        if (ch != '.') return false;
    }
    return true;
}

bool isGridSpace(char ch) noexcept {
    return ch == ' ' || ch == '\t';
}

std::vector<std::string_view> splitTokens(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && isGridSpace(line[i])) ++i;
        const std::size_t start = i;
        while (i < line.size() && !isGridSpace(line[i])) ++i;
        if (i > start) out.push_back(line.substr(start, i - start));
    }
    return out;
}

struct RawAreaBounds {
    std::size_t minR{}, maxR{}, minC{}, maxC{}, count{};
};

void recordAreaCell(std::unordered_map<std::string, RawAreaBounds>& raw, std::string_view token,
                    std::size_t r, std::size_t c) {
    if (isDotToken(token)) return;
    std::string key(token);
    auto it = raw.find(key);
    if (it == raw.end()) {
        raw.emplace(std::move(key), RawAreaBounds{r, r, c, c, 1});
        return;
    }
    auto& b = it->second;
    b.minR = std::min(b.minR, r);
    b.maxR = std::max(b.maxR, r);
    b.minC = std::min(b.minC, c);
    b.maxC = std::max(b.maxC, c);
    ++b.count;
}

std::size_t checkedGridAdd(std::size_t a, std::size_t b, const char* message) {
    if (a > std::numeric_limits<std::size_t>::max() - b) throw std::overflow_error(message);
    return a + b;
}

std::size_t checkedGridMul(std::size_t a, std::size_t b, const char* message) {
    if (a != 0 && b > std::numeric_limits<std::size_t>::max() / a) {
        throw std::overflow_error(message);
    }
    return a * b;
}

bool columnSpanWithin(std::size_t c, std::size_t cs, std::size_t cols) noexcept {
    return cs <= cols && c <= cols - cs;
}

struct GridOccupancy {
    std::size_t cols{1};
    std::size_t rows{0};
    std::vector<std::uint8_t> cells;

    void ensureRows(std::size_t needed) {
        if (needed <= rows) return;
        cells.resize(checkedGridMul(needed, cols, "Grid occupancy row size overflow"), 0);
        rows = needed;
    }

    void ensureCols(std::size_t needed) {
        if (needed <= cols) return;
        std::vector<std::uint8_t> grown(
            checkedGridMul(rows, needed, "Grid occupancy column size overflow"), 0);
        for (std::size_t r = 0; r < rows; ++r) {
            std::copy_n(cells.data() + r * cols, cols, grown.data() + r * needed);
        }
        cols = needed;
        cells = std::move(grown);
    }

    bool isFree(std::size_t r, std::size_t c, std::size_t rs, std::size_t cs) const {
        if (!columnSpanWithin(c, cs, cols)) return false;
        (void)checkedGridAdd(r, rs, "Grid row range overflow");
        for (std::size_t dr = 0; dr < rs; ++dr) {
            const std::size_t rowIdx = r + dr;
            if (rowIdx >= rows) break;
            for (std::size_t dc = 0; dc < cs; ++dc) {
                if (cells[rowIdx * cols + c + dc]) return false;
            }
        }
        return true;
    }

    void occupy(std::size_t r, std::size_t c, std::size_t rs, std::size_t cs) {
        ensureRows(checkedGridAdd(r, rs, "Grid row range overflow"));
        const std::size_t colEnd = checkedGridAdd(c, cs, "Grid column range overflow");
        const std::size_t writeEnd = std::min(colEnd, cols);
        for (std::size_t dr = 0; dr < rs; ++dr) {
            const std::size_t rowIdx = r + dr;
            for (std::size_t col = c; col < writeEnd; ++col) {
                cells[rowIdx * cols + col] = 1;
            }
        }
    }
};

std::optional<std::size_t> findRowFreeCol(const GridOccupancy& occ, std::size_t r,
                                          std::size_t rs, std::size_t cs) {
    if (cs > occ.cols) return std::nullopt;
    const std::size_t limit = occ.cols - cs;
    for (std::size_t c = 0;; ++c) {
        if (occ.isFree(r, c, rs, cs)) return c;
        if (c == limit) break;
    }
    return std::nullopt;
}

std::size_t findColFreeRow(const GridOccupancy& occ, std::size_t c,
                           std::size_t rs, std::size_t cs) {
    std::size_t r = 0;
    while (!occ.isFree(r, c, rs, cs)) ++r;
    return r;
}

void advanceAutoCursor(std::size_t cols, std::size_t cs, std::size_t& r, std::size_t& c) {
    ++c;
    if (!columnSpanWithin(c, cs, cols)) {
        c = 0;
        ++r;
    }
}

void findAutoSlot(const GridOccupancy& occ, std::size_t rs, std::size_t cs,
                  std::size_t& r, std::size_t& c) {
    if (!columnSpanWithin(c, cs, occ.cols)) {
        c = 0;
        ++r;
    }
    while (!occ.isFree(r, c, rs, cs)) advanceAutoCursor(occ.cols, cs, r, c);
}

bool isIntrinsicTrack(const GridTrack& t) noexcept {
    return t.kind == GridTrack::Kind::Auto || (t.kind == GridTrack::Kind::MinMax && !t.maxIsFr);
}

bool isFlexTrack(const GridTrack& t) noexcept {
    return t.kind == GridTrack::Kind::Fr || (t.kind == GridTrack::Kind::MinMax && t.maxIsFr);
}

float flexFactor(const GridTrack& t) noexcept {
    const float raw = t.kind == GridTrack::Kind::Fr ? t.units : t.maxVal;
    return raw > 0.f ? raw : 0.f;
}

bool spanHasIntrinsicTrack(const std::vector<GridTrack>& tracks, std::size_t start,
                           std::size_t span) noexcept {
    const std::size_t end = std::min(tracks.size(), start + span);
    for (std::size_t i = start; i < end; ++i) {
        if (isIntrinsicTrack(tracks[i])) return true;
    }
    return false;
}

float spanExtent(const std::vector<float>& sizes, std::size_t start, std::size_t span,
                 float gap) noexcept {
    const std::size_t end = std::min(sizes.size(), start + span);
    if (start >= end) return 0.f;
    float sum = gap * float(end - start - 1);
    for (std::size_t i = start; i < end; ++i) sum += sizes[i];
    return sum;
}

void initTrackSizes(const std::vector<GridTrack>& tracks, std::vector<float>& sizes,
                    std::vector<float>& limits) {
    const std::size_t n = tracks.size();
    sizes.assign(n, 0.f);
    limits.assign(n, std::numeric_limits<float>::infinity());
    for (std::size_t i = 0; i < n; ++i) {
        const auto& t = tracks[i];
        if (t.kind == GridTrack::Kind::Fixed) {
            sizes[i] = std::max(0.f, t.units);
            limits[i] = sizes[i];
        } else if (t.kind == GridTrack::Kind::MinMax) {
            sizes[i] = std::max(0.f, t.minPx);
            if (!t.maxIsFr) limits[i] = std::max(sizes[i], t.maxVal);
        }
    }
}

std::size_t countIntrinsicGrowable(const std::vector<GridTrack>& tracks,
                                   const std::vector<float>& sizes,
                                   const std::vector<float>& limits,
                                   std::size_t start, std::size_t end) noexcept {
    std::size_t count = 0;
    for (std::size_t i = start; i < end; ++i) {
        if (isIntrinsicTrack(tracks[i]) && sizes[i] < limits[i]) ++count;
    }
    return count;
}

float applyIntrinsicStep(const std::vector<GridTrack>& tracks, std::vector<float>& sizes,
                         const std::vector<float>& limits, std::size_t start, std::size_t end,
                         float share) noexcept {
    float used = 0.f;
    for (std::size_t i = start; i < end; ++i) {
        if (!isIntrinsicTrack(tracks[i]) || sizes[i] >= limits[i]) continue;
        const float room = limits[i] - sizes[i];
        const float add = std::min(share, room);
        sizes[i] += add;
        used += add;
    }
    return used;
}

void distributeSpanDeficit(const std::vector<GridTrack>& tracks, std::vector<float>& sizes,
                           const std::vector<float>& limits, std::size_t start,
                           std::size_t span, float required, float gap) noexcept {
    float deficit = required - spanExtent(sizes, start, span, gap);
    const std::size_t end = std::min(tracks.size(), start + span);
    for (std::size_t iter = 0; iter < span && deficit > 1e-4f; ++iter) {
        const std::size_t count = countIntrinsicGrowable(tracks, sizes, limits, start, end);
        if (count == 0) break;
        const float used = applyIntrinsicStep(tracks, sizes, limits, start, end,
                                              deficit / float(count));
        if (used <= 1e-5f) break;
        deficit = std::max(0.f, deficit - used);
    }
}

std::size_t countBoundedGrowable(const std::vector<float>& sizes,
                                 const std::vector<float>& limits) noexcept {
    std::size_t count = 0;
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        if (std::isfinite(limits[i]) && sizes[i] < limits[i]) ++count;
    }
    return count;
}

float applyBoundedStep(std::vector<float>& sizes, const std::vector<float>& limits,
                       float share) noexcept {
    float used = 0.f;
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        if (!std::isfinite(limits[i]) || sizes[i] >= limits[i]) continue;
        const float add = std::min(share, limits[i] - sizes[i]);
        sizes[i] += add;
        used += add;
    }
    return used;
}

void maximizeBoundedTracks(std::vector<float>& sizes, const std::vector<float>& limits,
                           float availSpace, float gap) noexcept {
    if (!std::isfinite(availSpace)) return;
    float freeSpace = availSpace - total(sizes, gap);
    for (std::size_t iter = 0; iter < sizes.size() && freeSpace > 1e-4f; ++iter) {
        const std::size_t count = countBoundedGrowable(sizes, limits);
        if (count == 0) break;
        const float used = applyBoundedStep(sizes, limits, freeSpace / float(count));
        if (used <= 1e-5f) break;
        freeSpace = std::max(0.f, freeSpace - used);
    }
}

void sumFlexState(const std::vector<GridTrack>& tracks, const std::vector<float>& sizes,
                  const std::vector<std::uint8_t>& frozen, float& usedFixed,
                  float& flexSum) noexcept {
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (frozen[i]) usedFixed += sizes[i];
        else flexSum += flexFactor(tracks[i]);
    }
}

bool freezeConstrainedFlex(const std::vector<GridTrack>& tracks, const std::vector<float>& sizes,
                           std::vector<std::uint8_t>& frozen, float unit) noexcept {
    bool frozeAny = false;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (frozen[i]) continue;
        if (unit * flexFactor(tracks[i]) < sizes[i]) {
            frozen[i] = 1;
            frozeAny = true;
        }
    }
    return frozeAny;
}

std::vector<std::uint8_t> initialFrozenFlexMask(const std::vector<GridTrack>& tracks) {
    std::vector<std::uint8_t> frozen(tracks.size(), 0);
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (!isFlexTrack(tracks[i])) frozen[i] = 1;
    }
    return frozen;
}

void applyFlexibleSizes(const std::vector<GridTrack>& tracks, std::vector<float>& sizes,
                        const std::vector<std::uint8_t>& frozen, float unit) noexcept {
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (!frozen[i]) sizes[i] = unit * flexFactor(tracks[i]);
    }
}

void spanFlexSummary(const std::vector<GridTrack>& tracks, const std::vector<float>& sizes,
                     std::size_t start, std::size_t span, float gap, float& totalFr,
                     float& nonFlexSize) noexcept {
    const std::size_t end = std::min(tracks.size(), start + span);
    totalFr = 0.f;
    nonFlexSize = end > start ? gap * float(end - start - 1) : 0.f;
    for (std::size_t i = start; i < end; ++i) {
        if (isFlexTrack(tracks[i])) totalFr += flexFactor(tracks[i]);
        else nonFlexSize += sizes[i];
    }
}

void applyIntrinsicFlexUnit(const std::vector<GridTrack>& tracks, std::vector<float>& sizes,
                            float unit) noexcept {
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (isFlexTrack(tracks[i])) sizes[i] = std::max(sizes[i], unit * flexFactor(tracks[i]));
    }
}

template <class PlacedVec, class MeasureFn>
void resolveIntrinsicFlexTracks(const PlacedVec& items, const std::vector<GridTrack>& tracks,
                                std::vector<float>& sizes, float gap, bool isCol,
                                MeasureFn&& measureItem) {
    if (tracks.empty()) return;
    float unit = 0.f;
    for (const auto& item : items) {
        const std::size_t start = isCol ? item.col : item.row;
        const std::size_t span = isCol ? item.colSpan : item.rowSpan;
        float totalFr = 0.f;
        float nonFlexSize = 0.f;
        spanFlexSummary(tracks, sizes, start, span, gap, totalFr, nonFlexSize);
        if (totalFr <= 0.f) continue;
        const float req = measureItem(item);
        if (!std::isfinite(req)) continue;
        const float childNeed = std::max(0.f, req - nonFlexSize);
        unit = std::max(unit, childNeed / totalFr);
    }
    applyIntrinsicFlexUnit(tracks, sizes, unit);
}

void expandFlexibleTracks(const std::vector<GridTrack>& tracks, std::vector<float>& sizes,
                          float availSpace, float gap) {
    if (!std::isfinite(availSpace) || tracks.empty()) return;
    const std::size_t n = tracks.size();
    auto frozen = initialFrozenFlexMask(tracks);
    const float gapTotal = n > 1 ? gap * float(n - 1) : 0.f;
    for (std::size_t iter = 0; iter <= n; ++iter) {
        float usedFixed = gapTotal;
        float flexSum = 0.f;
        sumFlexState(tracks, sizes, frozen, usedFixed, flexSum);
        if (flexSum <= 0.f) return;
        const float unit = std::max(0.f, availSpace - usedFixed) / flexSum;
        if (freezeConstrainedFlex(tracks, sizes, frozen, unit)) continue;
        applyFlexibleSizes(tracks, sizes, frozen, unit);
        return;
    }
}

std::vector<float> computeTrackOffsets(const std::vector<float>& sizes, float gap) {
    std::vector<float> offsets(sizes.size(), 0.f);
    for (std::size_t i = 1; i < sizes.size(); ++i) {
        offsets[i] = offsets[i - 1] + sizes[i - 1] + gap;
    }
    return offsets;
}

struct ResolvedGridSpec {
    Widget* widget{};
    std::optional<std::size_t> row{};
    std::optional<std::size_t> col{};
    std::size_t rowSpan{1};
    std::size_t colSpan{1};
};

void validateGridSpecRange(const ResolvedGridSpec& spec) {
    if (spec.row) (void)checkedGridAdd(*spec.row, spec.rowSpan, "Grid row range overflow");
    if (spec.col) (void)checkedGridAdd(*spec.col, spec.colSpan, "Grid column range overflow");
}

bool isBetterBreakpoint(const ContainerBreakpoint& cand, const ContainerBreakpoint& best) noexcept {
    if (cand.minWidth != best.minWidth) return cand.minWidth > best.minWidth;
    if (cand.minHeight != best.minHeight) return cand.minHeight > best.minHeight;
    return true;
}

bool isDefiniteConstraint(float availW, float availH) noexcept {
    return std::isfinite(availW) && availW >= 0.f && !std::isnan(availH) && availH >= 0.f;
}

bool matchesHeight(float availH, float minHeight, float maxHeight) noexcept {
    if (minHeight > 0.f && !std::isfinite(availH)) return false;
    return availH >= minHeight && availH <= maxHeight;
}

bool constraintChanged(SizeF prev, bool hasPrev, float availW, float availH) noexcept {
    return !hasPrev || prev.width != availW || prev.height != availH;
}

std::size_t clampChildIndex(std::size_t idx, std::size_t count) noexcept {
    return count == 0 ? 0 : std::min(idx, count - 1);
}

struct ScopedBoolFlag {
    bool& flag;
    explicit ScopedBoolFlag(bool& f) noexcept : flag(f) { flag = true; }
    ~ScopedBoolFlag() { flag = false; }
    ScopedBoolFlag(const ScopedBoolFlag&) = delete;
    ScopedBoolFlag& operator=(const ScopedBoolFlag&) = delete;
};

RectF position(RectF area, SizeF size, std::optional<RectF> anchor) {
    const float aw = sanitizeNonNeg(area.width);
    const float ah = sanitizeNonNeg(area.height);
    const float ax = std::isfinite(area.x) ? area.x : 0.f;
    const float ay = std::isfinite(area.y) ? area.y : 0.f;
    const float w = clampSafe(size.width, 0.f, aw);
    const float h = clampSafe(size.height, 0.f, ah);
    if (!anchor) return {ax + (aw - w) / 2, ay + (ah - h) / 2, w, h};
    float x = anchor->x, y = anchor->bottom();
    if (x + w > ax + aw) x = anchor->right() - w;
    if (y + h > ay + ah) y = anchor->y - h;
    return {clampSafe(x, ax, (ax + aw) - w), clampSafe(y, ay, (ay + ah) - h), w, h};
}

template <class Ref>
Widget* attachedOverlayChild(const Ref& childRef, const Widget* owner) {
    Widget* child = nullptr;
    childRef.invoke([&](Widget& w) {
        if (w.parent() == owner) child = &w;
    });
    return child;
}

void paintOverlayBackdrop(Painter& p, UiContext& c, RectF area, const Widget& child, bool anchored) {
    if (!anchored) c.fill(p, area, c.theme.scrim);
    const bool menu = anchored || child.role == SemanticRole::Menu;
    c.shadow(p, child.bounds, c.surfaceRadius(menu ? 8.f : 12.f), menu ? Elevation::Menu : Elevation::Dialog);
}

RectF positionLayer(RectF area, SizeF size, std::optional<RectF> anchor, WeakRef<Widget> header) {
    auto box = position(area, size, anchor);
    if (!anchor) return box;
    header.invoke([&](Widget& w) {
        if (w.role != SemanticRole::Menu) {
            if (w.resolvedDirection() == LayoutDirection::Rtl)
                box.x = clampSafe(anchor->right() - box.width, area.x, area.right() - box.width);
            return;
        }
        // A submenu flips across its parent, keeping the triggering row reachable.
        const float left = w.bounds.x - area.x, right = area.right() - anchor->x;
        const bool forward = right >= box.width || (left < box.width && right >= left);
        const float x = forward ? anchor->x : w.bounds.x - box.width;
        box.x = clampSafe(x, area.x, area.right() - box.width);
        box.y = clampSafe(anchor->y, area.y, area.bottom() - box.height);
    });
    return box;
}

// A dropdown can be taller than the space on either side. Preserve the
// trigger and let the menu scroll. Point anchors keep the full viewport.
RectF dropdownArea(RectF area, const Widget& menu, RectF trigger) {
    const float top = trigger.y - area.y, bottom = area.bottom() - trigger.bottom();
    if (trigger.height <= 1.f || std::max(top, bottom) < 40.f) return area;
    if (menu.bounds.y >= trigger.bottom() && bottom >= 40.f) {
        area.y = trigger.bottom();
        area.height = bottom;
    } else if (menu.bounds.bottom() <= trigger.y && top >= 40.f) {
        area.height = top;
    }
    return area;
}

RectF overlayPosition(RectF area, Widget& w, std::optional<RectF> anchor, WeakRef<Widget> header) {
    float limit = area.height;
    if (w.role == SemanticRole::Menu && anchor && anchor->height > 1.f) {
        const float room = std::max(anchor->y - area.y, area.bottom() - anchor->bottom());
        if (room >= 40.f) limit = std::min(limit, room);
    }
    auto size = w.measureCached(area.width, limit);
    size.height = std::min(size.height, limit);
    return positionLayer(area, size, anchor, header);
}

template <class Layers>
RectF overlayChildBox(RectF area, Widget* child, const Widget* owner, const Layers& layers) {
    RectF box = area;
    for (const auto& layer : layers) {
        auto* w = attachedOverlayChild(layer.widget, owner);
        if (!w) continue;
        if (w == child) return overlayPosition(area, *w, layer.anchor, layer.interactiveHeader);
        // Descendant submenus share the dropdown's side of the original trigger.
        if (child->role == SemanticRole::Menu && w->role == SemanticRole::Menu && w->visible && layer.anchor)
            area = dropdownArea(area, *w, *layer.anchor);
    }
    return box;
}

template <class Layers>
void pruneOverlayLayers(Layers& layers, const Widget* owner) {
    std::erase_if(layers, [owner](const auto& layer) {
        bool attached = false;
        layer.widget.invoke([&](const Widget& w) { attached = (w.parent() == owner); });
        return !attached;
    });
}

bool visibleLayer(const auto& layer, const Widget* owner) {
    const auto* child = attachedOverlayChild(layer.widget, owner);
    return child && child->visible;
}

template <class Layers>
const typename Layers::value_type* topVisibleLayer(const Layers& layers, const Widget* owner) {
    for (auto it = layers.rbegin(); it != layers.rend(); ++it)
        if (visibleLayer(*it, owner)) return &(*it);
    return nullptr;
}

template <class Layers>
std::size_t findHeaderLayer(const Layers& layers, const Widget* owner, auto matches) {
    for (std::size_t i = layers.size(); i > 0; --i) {
        const auto& layer = layers[i - 1];
        if (!visibleLayer(layer, owner)) continue;
        if (!layer.anchor) break;
        bool match = false;
        layer.interactiveHeader.invoke([&](Widget& header) { match = matches(header); });
        if (match) return i - 1;
    }
    return layers.size();
}

template <class Layers>
std::size_t outsideDismissIndex(const Layers& layers, const Widget* owner) {
    std::size_t index = layers.size();
    for (std::size_t i = layers.size(); i > 0; --i) {
        const auto& layer = layers[i - 1];
        const auto* child = attachedOverlayChild(layer.widget, owner);
        if (!child || !child->visible) continue;
        if (index == layers.size()) index = i - 1;
        if (!layer.anchor || child->role != SemanticRole::Menu) break;
        index = i - 1;
    }
    return index;
}

template <class Layers>
std::size_t findTopLayerIndex(const Layers& layers) {
    for (std::size_t i = layers.size(); i > 0; --i) {
        bool vis = false;
        layers[i - 1].widget.invoke([&](const Widget& w) { vis = w.visible; });
        if (vis) return i - 1;
    }
    return layers.size() - 1;
}
template <class PlacedVec>
void placeDefiniteItems(const std::vector<ResolvedGridSpec>& specs, GridOccupancy& occ,
                        PlacedVec& items) {
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const auto& s = specs[i];
        if (!s.row.has_value() || !s.col.has_value()) continue;
        occ.occupy(*s.row, *s.col, s.rowSpan, s.colSpan);
        items[i] = {s.widget, *s.row, *s.col, s.rowSpan, s.colSpan};
    }
}

template <class PlacedVec>
void placeRowLockedItems(const std::vector<ResolvedGridSpec>& specs, GridOccupancy& occ,
                         PlacedVec& items) {
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const auto& s = specs[i];
        if (!s.row.has_value() || s.col.has_value()) continue;
        std::size_t r = *s.row;
        std::size_t c = 0;
        if (auto found = findRowFreeCol(occ, r, s.rowSpan, s.colSpan)) {
            c = *found;
        } else {
            c = occ.cols;
            occ.ensureCols(checkedGridAdd(c, s.colSpan, "Grid column range overflow"));
        }
        occ.occupy(r, c, s.rowSpan, s.colSpan);
        items[i] = {s.widget, r, c, s.rowSpan, s.colSpan};
    }
}

template <class PlacedVec>
void placeAutoItems(const std::vector<ResolvedGridSpec>& specs, GridOccupancy& occ,
                    PlacedVec& items) {
    std::size_t cursorR = 0;
    std::size_t cursorC = 0;
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const auto& s = specs[i];
        if (s.row.has_value()) continue;
        std::size_t r = cursorR;
        std::size_t c = cursorC;
        if (s.col.has_value()) {
            c = *s.col;
            r = findColFreeRow(occ, c, s.rowSpan, s.colSpan);
        } else {
            findAutoSlot(occ, s.rowSpan, s.colSpan, cursorR, cursorC);
            r = cursorR;
            c = cursorC;
            cursorC = checkedGridAdd(cursorC, s.colSpan, "Grid column range overflow");
            if (cursorC >= occ.cols) {
                cursorC = 0;
                ++cursorR;
            }
        }
        occ.occupy(r, c, s.rowSpan, s.colSpan);
        items[i] = {s.widget, r, c, s.rowSpan, s.colSpan};
    }
}

std::size_t computeRequiredCols(const std::vector<ResolvedGridSpec>& specs,
                                std::size_t explicitCols, std::size_t areaCols) {
    std::size_t cols = std::max<std::size_t>({1, explicitCols, areaCols});
    for (const auto& s : specs) {
        const std::size_t needed = s.col.has_value()
                                       ? checkedGridAdd(*s.col, s.colSpan, "Grid column range overflow")
                                       : s.colSpan;
        cols = std::max(cols, needed);
    }
    return cols;
}

void buildResolvedTracks(const std::vector<GridTrack>& explicitTracks, const GridTrack& implicitTrack,
                         std::size_t count, std::vector<GridTrack>& out) {
    out.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = i < explicitTracks.size() ? explicitTracks[i] : implicitTrack;
    }
}

template <class PlacedVec>
void measureSingleColItems(const PlacedVec& items, const std::vector<GridTrack>& cols,
                           std::vector<float>& widths, const std::vector<float>& limits,
                           float w, float h) {
    for (const auto& item : items) {
        if (item.colSpan != 1 || !isIntrinsicTrack(cols[item.col])) continue;
        const float req = item.widget->measureCached(w, h).width;
        widths[item.col] = std::max(widths[item.col], std::min(limits[item.col], req));
    }
}

template <class PlacedVec>
void measureSpanColItems(const PlacedVec& items, const std::vector<GridTrack>& cols,
                         std::vector<float>& widths, const std::vector<float>& limits,
                         float w, float h, float colGapPx) {
    std::vector<std::size_t> spanIndices;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (item.colSpan > 1 && spanHasIntrinsicTrack(cols, item.col, item.colSpan))
            spanIndices.push_back(i);
    }
    std::stable_sort(spanIndices.begin(), spanIndices.end(), [&](std::size_t a, std::size_t b) {
        return items[a].colSpan < items[b].colSpan;
    });
    for (std::size_t idx : spanIndices) {
        const auto& item = items[idx];
        const float req = item.widget->measureCached(w, h).width;
        distributeSpanDeficit(cols, widths, limits, item.col, item.colSpan, req, colGapPx);
    }
}

template <class PlacedVec>
void measureSingleRowItems(const PlacedVec& items, const std::vector<GridTrack>& rows,
                           const std::vector<float>& widths, std::vector<float>& heights,
                           const std::vector<float>& limits, float h, float colGapPx) {
    for (const auto& item : items) {
        if (item.rowSpan != 1 || !isIntrinsicTrack(rows[item.row])) continue;
        const float itemW = spanExtent(widths, item.col, item.colSpan, colGapPx);
        const float req = item.widget->measureCached(itemW, h).height;
        heights[item.row] = std::max(heights[item.row], std::min(limits[item.row], req));
    }
}

template <class PlacedVec>
void measureSpanRowItems(const PlacedVec& items, const std::vector<GridTrack>& rows,
                         const std::vector<float>& widths, std::vector<float>& heights,
                         const std::vector<float>& limits, float h, float rowGapPx,
                         float colGapPx) {
    std::vector<std::size_t> spanIndices;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (item.rowSpan > 1 && spanHasIntrinsicTrack(rows, item.row, item.rowSpan))
            spanIndices.push_back(i);
    }
    std::stable_sort(spanIndices.begin(), spanIndices.end(), [&](std::size_t a, std::size_t b) {
        return items[a].rowSpan < items[b].rowSpan;
    });
    for (std::size_t idx : spanIndices) {
        const auto& item = items[idx];
        const float itemW = spanExtent(widths, item.col, item.colSpan, colGapPx);
        const float req = item.widget->measureCached(itemW, h).height;
        distributeSpanDeficit(rows, heights, limits, item.row, item.rowSpan, req, rowGapPx);
    }
}
} // namespace

SizeF FlowBox::layoutRows(RectF box, bool place) {
    const bool rtl = resolvedDirection() == LayoutDirection::Rtl;
    const float gap = sanitizeNonNeg(columnGap);
    bool hasItemOnLine = false;
    float x = 0.f, y = 0.f, lineHeight = 0.f, widest = 0.f;
    for (const auto& child : children()) {
        if (!child->visible) continue;
        const auto size = child->measureCached(box.width, std::numeric_limits<float>::infinity());
        const float w = std::min(box.width, sanitizeNonNeg(size.width));
        const float h = sanitizeNonNeg(size.height);
        if (hasItemOnLine && x + gap + w > box.width) {
            y += lineHeight + sanitizeNonNeg(rowGap);
            x = lineHeight = 0.f;
        } else if (hasItemOnLine) {
            x += gap;
        }
        hasItemOnLine = true;
        if (place) child->arrange({rtl ? box.right() - x - w : box.x + x, box.y + y, w, h});
        x += w;
        widest = std::max(widest, x);
        lineHeight = std::max(lineHeight, h);
    }
    return {widest, y + lineHeight};
}

SizeF FlowBox::measure(float w, float) {
    const float width = sized({std::max(0.f, w), 0.f}).width;
    return sized(layoutRows({0.f, 0.f, width, 0.f}, false));
}

void FlowBox::arrange(RectF box) {
    box.width = sanitizeNonNeg(box.width);
    setBounds(box);
    layoutRows(box, true);
}

SizeF FlexBox::measure(float w, float h) {
    Axes axes{direction == Direction::Row};
    auto pad = effectiveInsets(*this);
    auto space = insetBox({0, 0, w, h}, pad);
    detail::ScopedFlexScratch scratch(contextPtr());
    buildLines(*this, axes, {space.width, space.height}, scratch.frame);
    float length = 0, depth = 0;
    for (const auto& row : scratch.frame.lines) {
        length = std::max(length, row.length);
        depth += row.depth;
    }
    if (!scratch.frame.lines.empty()) depth += gap * (scratch.frame.lines.size() - 1);
    auto totalSize = axes.size(length, depth);
    return sized({totalSize.width + pad.left + pad.right, totalSize.height + pad.top + pad.bottom});
}

void FlexBox::arrange(RectF rect) {
    auto* ctx = contextPtr();
    if (ctx && reuseArrangeEpoch_ == ctx->layoutEpoch() && ctx->reuseArrangement(*this, rect)) {
        ++ctx->reusedArrangements;
        return;
    }
    setBounds(rect);
    auto b = insetBox(rect, effectiveInsets(*this));
    Axes axes{direction == Direction::Row};
    detail::ScopedFlexScratch scratch(contextPtr());
    buildLines(*this, axes, {b.width, b.height}, scratch.frame);
    float cross = 0;
    for (auto& row : scratch.frame.lines) {
        if (!wrap) row.depth = axes.cross({b.width, b.height});
        arrangeLine(*this, scratch.frame, row, b, cross, axes);
        cross += row.depth + gap;
    }
}

GridBox::GridBox(std::vector<GridTrack> columns, float gap)
    : gap(gap), columns_(std::move(columns)) {
    if (columns_.empty()) columns_.push_back(GridTrack::fr());
}

GridBox::GridBox(std::vector<GridTrack> columns, std::vector<GridTrack> rows,
                 float rowGapVal, float colGapVal)
    : gap(colGapVal), rowGap(rowGapVal), colGap(colGapVal),
      columns_(std::move(columns)), rows_(std::move(rows)) {
    if (columns_.empty()) columns_.push_back(GridTrack::fr());
}

void GridBox::setColumns(std::vector<GridTrack> columns) {
    columns_ = std::move(columns);
    if (columns_.empty()) columns_.push_back(GridTrack::fr());
    ++configVersion_;
}

void GridBox::setRows(std::vector<GridTrack> rows) {
    rows_ = std::move(rows);
    ++configVersion_;
}

void GridBox::setAreas(std::vector<std::string> areas) {
    areas_.clear();
    areaRows_ = areas.size();
    areaCols_ = 0;
    std::unordered_map<std::string, RawAreaBounds> raw;
    for (std::size_t r = 0; r < areas.size(); ++r) {
        auto tokens = splitTokens(areas[r]);
        areaCols_ = std::max(areaCols_, tokens.size());
        for (std::size_t c = 0; c < tokens.size(); ++c) recordAreaCell(raw, tokens[c], r, c);
    }
    for (const auto& [name, b] : raw) {
        const std::size_t rs = b.maxR - b.minR + 1;
        const std::size_t cs = b.maxC - b.minC + 1;
        if (b.count == checkedGridMul(rs, cs, "Grid area size overflow")) {
            areas_.emplace(name, AreaRect{b.minR, b.minC, rs, cs});
        }
    }
    ++configVersion_;
}

void GridBox::setPlacement(const Widget& child, GridPlacement placement) {
    placements_[child.nodeId()] = std::move(placement);
    ++configVersion_;
}

void GridBox::clearPlacement(const Widget& child) {
    if (placements_.erase(child.nodeId()) > 0) ++configVersion_;
}

std::optional<GridPlacement> GridBox::placement(const Widget& child) const {
    auto it = placements_.find(child.nodeId());
    if (it == placements_.end()) return std::nullopt;
    return it->second;
}

void GridBox::setImplicitRowTrack(GridTrack track) {
    implicitRow_ = track;
    ++configVersion_;
}

void GridBox::setImplicitColTrack(GridTrack track) {
    implicitCol_ = track;
    ++configVersion_;
}

bool GridBox::versionsMatch() const noexcept {
    auto* c = contextPtr();
    auto epoch = c ? c->layoutEpoch() : 0;
    return epoch != 0 && epoch == trackEpoch_ && structureVersion() == trackVersion_ &&
           configVersion_ == trackConfigVersion_;
}

bool GridBox::metricsMatch(float w, float h) const noexcept {
    return trackW_ == w && trackH_ == h && trackRowGap_ == sanitizeNonNeg(effectiveRowGap()) &&
           trackColGap_ == sanitizeNonNeg(effectiveColGap()) && trackDirection_ == resolvedDirection();
}

bool GridBox::tracksValid(float w, float h) const noexcept {
    return versionsMatch() && metricsMatch(w, h);
}

void GridBox::buildPlacementGrid() {
    std::vector<ResolvedGridSpec> specs;
    specs.reserve(children().size());
    for (auto& child : children()) {
        if (!child->visible) continue;
        ResolvedGridSpec spec{child.get(), std::nullopt, std::nullopt, 1, 1};
        if (auto it = placements_.find(child->nodeId()); it != placements_.end()) {
            const auto& p = it->second;
            if (auto ait = areas_.find(p.areaName); !p.areaName.empty() && ait != areas_.end()) {
                spec.row = ait->second.row;
                spec.col = ait->second.col;
                spec.rowSpan = ait->second.rowSpan;
                spec.colSpan = ait->second.colSpan;
            } else {
                spec.row = p.row;
                spec.col = p.col;
                spec.rowSpan = p.rowSpan;
                spec.colSpan = p.colSpan;
            }
        }
        spec.rowSpan = std::max<std::size_t>(1, spec.rowSpan);
        spec.colSpan = std::max<std::size_t>(1, spec.colSpan);
        validateGridSpecRange(spec);
        specs.push_back(spec);
    }
    const std::size_t numCols = computeRequiredCols(specs, columns_.size(), areaCols_);
    GridOccupancy occ{numCols, 0, {}};
    std::vector<PlacedItem> nextItems(specs.size());
    placeDefiniteItems(specs, occ, nextItems);
    placeRowLockedItems(specs, occ, nextItems);
    placeAutoItems(specs, occ, nextItems);
    items_ = std::move(nextItems);
    const std::size_t numRows = std::max({rows_.size(), areaRows_, occ.rows});
    buildResolvedTracks(columns_, implicitCol_, occ.cols, resolvedCols_);
    buildResolvedTracks(rows_, implicitRow_, numRows, resolvedRows_);
}

void GridBox::sizeColumnTracks(float w, float h, float colGapPx) {
    std::vector<float> limits;
    initTrackSizes(resolvedCols_, widths_, limits);
    measureSingleColItems(items_, resolvedCols_, widths_, limits, w, h);
    measureSpanColItems(items_, resolvedCols_, widths_, limits, w, h, colGapPx);
    maximizeBoundedTracks(widths_, limits, w, colGapPx);
    if (std::isfinite(w)) {
        expandFlexibleTracks(resolvedCols_, widths_, w, colGapPx);
    } else {
        resolveIntrinsicFlexTracks(items_, resolvedCols_, widths_, colGapPx, true,
                                   [&](const PlacedItem& item) {
                                       return item.widget->measureCached(w, h).width;
                                   });
    }
}

void GridBox::sizeRowTracks(float h, float rowGapPx, float colGapPx) {
    std::vector<float> limits;
    initTrackSizes(resolvedRows_, heights_, limits);
    measureSingleRowItems(items_, resolvedRows_, widths_, heights_, limits, h, colGapPx);
    measureSpanRowItems(items_, resolvedRows_, widths_, heights_, limits, h, rowGapPx, colGapPx);
    maximizeBoundedTracks(heights_, limits, h, rowGapPx);
    if (std::isfinite(h)) {
        expandFlexibleTracks(resolvedRows_, heights_, h, rowGapPx);
    } else {
        resolveIntrinsicFlexTracks(items_, resolvedRows_, heights_, rowGapPx, false,
                                   [&](const PlacedItem& item) {
                                       const float itemW =
                                           spanExtent(widths_, item.col, item.colSpan, colGapPx);
                                       return item.widget->measureCached(itemW, h).height;
                                   });
    }
}

SizeF GridBox::measure(float w, float h) {
    const float rowGapPx = sanitizeNonNeg(effectiveRowGap());
    const float colGapPx = sanitizeNonNeg(effectiveColGap());
    buildPlacementGrid();
    sizeColumnTracks(w, h, colGapPx);
    sizeRowTracks(h, rowGapPx, colGapPx);
    auto* c = contextPtr();
    trackEpoch_ = c ? c->layoutEpoch() : 0;
    trackVersion_ = structureVersion();
    trackConfigVersion_ = configVersion_;
    trackDirection_ = resolvedDirection();
    trackW_ = w;
    trackH_ = h;
    trackRowGap_ = rowGapPx;
    trackColGap_ = colGapPx;
    return sized({total(widths_, colGapPx), total(heights_, rowGapPx)});
}

void GridBox::arrange(RectF b) {
    setBounds(b);
    if (!tracksValid(b.width, b.height)) measure(b.width, b.height);
    const float rowGapPx = sanitizeNonNeg(effectiveRowGap());
    const float colGapPx = sanitizeNonNeg(effectiveColGap());
    const auto colOffsets = computeTrackOffsets(widths_, colGapPx);
    const auto rowOffsets = computeTrackOffsets(heights_, rowGapPx);
    const bool rtl = resolvedDirection() == LayoutDirection::Rtl;
    for (const auto& item : items_) {
        const float itemW = spanExtent(widths_, item.col, item.colSpan, colGapPx);
        const float itemH = spanExtent(heights_, item.row, item.rowSpan, rowGapPx);
        const float x = rtl ? (b.right() - colOffsets[item.col] - itemW)
                            : (b.x + colOffsets[item.col]);
        const float y = b.y + rowOffsets[item.row];
        item.widget->arrange({x, y, itemW, itemH});
    }
}

bool ContainerBreakpoint::matches(float availW, float availH) const noexcept {
    return std::isfinite(availW) && availW >= minWidth && availW <= maxWidth &&
           matchesHeight(availH, minHeight, maxHeight);
}

Widget& ContainerQueryBox::addBreakpoint(float minWidth, std::unique_ptr<Widget> child,
                                         float minHeight, std::string name) {
    ContainerBreakpoint rule;
    rule.minWidth = minWidth;
    rule.minHeight = minHeight;
    rule.childIndex = children().size();
    rule.name = std::move(name);
    return addBreakpoint(std::move(rule), std::move(child));
}

Widget& ContainerQueryBox::addBreakpoint(ContainerBreakpoint rule, std::unique_ptr<Widget> child) {
    rule.childIndex = children().size();
    breakpoints_.push_back(std::move(rule));
    hasConstraint_ = false;
    return add(std::move(child));
}

void ContainerQueryBox::setBreakpoints(std::vector<ContainerBreakpoint> rules) {
    breakpoints_ = std::move(rules);
    hasConstraint_ = false;
}

std::pair<std::size_t, std::string> ContainerQueryBox::resolveSelection(float availW,
                                                                        float availH) const {
    const std::size_t count = children().size();
    if (selector) return {clampChildIndex(selector(availW, availH), count), {}};
    const ContainerBreakpoint* best = nullptr;
    for (const auto& bp : breakpoints_) {
        if (!bp.matches(availW, availH)) continue;
        if (!best || isBetterBreakpoint(bp, *best)) best = &bp;
    }
    if (best) return {clampChildIndex(best->childIndex, count), best->name};
    return {0, {}};
}

void ContainerQueryBox::syncVisibility() {
    if (breakpoints_.empty() && !selector) {
        for (auto& child : children()) child->visible = true;
        return;
    }
    activeIndex_ = clampChildIndex(activeIndex_, children().size());
    for (std::size_t i = 0; i < children().size(); ++i) {
        children()[i]->visible = (i == activeIndex_);
    }
}

void ContainerQueryBox::evaluateConstraint(float availW, float availH) {
    if (evaluating_) return;
    if (!isDefiniteConstraint(availW, availH)) {
        syncVisibility();
        return;
    }
    ScopedBoolFlag guard(evaluating_);
    auto [nextIdx, nextName] = resolveSelection(availW, availH);
    activeIndex_ = nextIdx;
    activeName_ = std::move(nextName);
    syncVisibility();
    const bool changed = constraintChanged(lastConstraint_, hasConstraint_, availW, availH);
    lastConstraint_ = {availW, availH};
    hasConstraint_ = true;
    if (changed && onBreakpoint) onBreakpoint(availW, availH);
}

SizeF ContainerQueryBox::measure(float availW, float availH) {
    evaluateConstraint(availW, availH);
    return Widget::measure(availW, availH);
}

void ContainerQueryBox::arrange(RectF box) {
    evaluateConstraint(box.width, box.height);
    Widget::arrange(box);
}

void StackBox::sync() {
    for (size_t i = 0; i < children().size(); ++i)
        children()[i]->visible = i == active;
}
SizeF StackBox::measure(float w, float h) {
    sync();
    return Widget::measure(w, h);
}
void StackBox::arrange(RectF b) {
    sync();
    Widget::arrange(b);
}

OverlayStack* OverlayStack::ancestor(Widget& w) {
    for (auto* p = w.parent(); p; p = p->parent())
        if (auto* stack = dynamic_cast<OverlayStack*>(p)) return stack;
    return nullptr;
}

Widget* OverlayStack::top() const {
    const auto* layer = topVisibleLayer(layers_, this);
    if (!layer) return nullptr;
    Widget* result{};
    layer->widget.invoke([&](Widget& w) { result = &w; });
    return result;
}

bool OverlayStack::hostsWindowContent(const Widget& content) const {
    if (parent()) return false;
    const auto isLayer = [&](const Widget* widget) {
        return std::any_of(layers_.begin(), layers_.end(), [&](const Layer& layer) {
            return attachedOverlayChild(layer.widget, this) == widget;
        });
    };
    if (isLayer(&content)) return false;
    return std::none_of(children().begin(), children().end(), [&](const auto& other) {
        return other.get() != &content && other->visible && !other->isDevToolsOverlay && !isLayer(other.get());
    });
}

Widget* OverlayStack::focusScope() {
    auto* active = top();
    return active ? active : this;
}

WeakRef<Widget> OverlayStack::returnFocus(UiContext& c, WeakRef<Widget> header) {
    auto previous = c.focused() ? WeakRef<Widget>(*c.focused()) : WeakRef<Widget>{};
    auto index = layers_.size();
    header.invoke([&](Widget& next) {
        index = findHeaderLayer(layers_, this, [&](Widget& current) { return &current == &next; });
    });
    if (index == layers_.size()) return previous;

    previous = layers_[index].previous;
    dismissThrough(c, index, false);
    return previous;
}

void OverlayStack::dismissThrough(UiContext& c, std::size_t index, bool restoreFocus) {
    // Snapshot descendants first. Only the last dismissal may restore workspace focus.
    std::vector<WeakRef<Widget>> retiring;
    for (auto i = layers_.size(); i > index; --i) {
        const auto& layer = layers_[i - 1];
        if (visibleLayer(layer, this)) retiring.push_back(layer.widget);
    }
    for (std::size_t i = 0; i < retiring.size(); ++i) {
        // A dismissal callback may have installed a new layer.
        auto* child = attachedOverlayChild(retiring[i], this);
        if (!child || child != top()) break;
        if (!restoreFocus || i + 1 < retiring.size()) layers_[findTopLayerIndex(layers_)].previous = {};
        close(c);
    }
}

Widget& OverlayStack::push(std::unique_ptr<Widget> child, UiContext& c, std::optional<RectF> anchor,
                           WeakRef<Widget> interactiveHeader) {
    pruneOverlayLayers(layers_, this);
    auto previous = returnFocus(c, interactiveHeader);
    auto& w = add(std::move(child));
    layers_.push_back({WeakRef<Widget>(w), previous, interactiveHeader, anchor});
    if (anchor.has_value() || w.role == SemanticRole::Menu) {
        c.registerTransientOverlay(*this, w);
    }
    c.cancelCapture();
    c.hover(nullptr);
    c.cancelTooltip();
    arrange(bounds);
    c.focusInitial(w);
    return w;
}

bool OverlayStack::close(UiContext& c) {
    pruneOverlayLayers(layers_, this);
    if (layers_.empty()) return false;
    const std::size_t idx = findTopLayerIndex(layers_);
    auto layer = layers_[idx];
    layers_.erase(layers_.begin() + static_cast<std::ptrdiff_t>(idx));
    const std::size_t layersAfterPop = layers_.size();
    layer.widget.invoke([&](Widget& w) { c.destroyLater(w); });
    const auto epochBeforeDismiss = c.focusEpoch();
    layer.widget.invoke([&](Widget& w) { w.onDismiss(c); });
    const bool restore = !c.isBlurring() && layers_.size() == layersAfterPop &&
                         c.focusEpoch() == epochBeforeDismiss;
    if (restore) {
        auto* scope = focusScope();
        layer.previous.invoke([&](Widget& w) {
            if (w.interactive() && w.within(*scope)) c.focus(&w, FocusReason::Restore);
        });
    }
    return true;
}

Widget* OverlayStack::hitTest(float x, float y) {
    auto* active = top();
    if (!active) return Widget::hitTest(x, y);
    if (!visible || !contains(clippedBounds, x, y)) return nullptr;
    if (auto* hit = active->hitTest(x, y)) return hit;
    return this;
}

void OverlayStack::arrange(RectF b) {
    WeakRef<OverlayStack> self(*this);
    setBounds(b);
    pruneOverlayLayers(layers_, this);
    std::vector<WeakRef<Widget>> childSnapshot;
    childSnapshot.reserve(children().size());
    for (auto& child : children()) childSnapshot.emplace_back(*child);
    for (const auto& childRef : childSnapshot) {
        if (!self.alive()) return;
        Widget* child = attachedOverlayChild(childRef, this);
        if (!child || !child->visible) continue;
        const auto layerSnapshot = layers_;
        const RectF box = overlayChildBox(b, child, this, layerSnapshot);
        if (!self.alive()) return;
        child = attachedOverlayChild(childRef, this);
        if (child && child->visible) child->arrange(box);
    }
}

void OverlayStack::paintChildren(Painter& p, UiContext& c) {
    const auto stackId = p.semanticId();
    for (auto& child : children()) {
        if (!child->visible) continue;
        for (const auto& layer : layers_) {
            if (attachedOverlayChild(layer.widget, this) != child.get()) continue;
            p.setSemanticId(stackId);
            paintOverlayBackdrop(p, c, bounds, *child, layer.anchor.has_value());
            break;
        }
        child->paintTree(p, c);
    }
}

Widget* OverlayStack::headerAt(float x, float y) const {
    const auto index = findHeaderLayer(layers_, this, [&](Widget& w) {
        return w.interactive() && w.within(*this) && contains(w.clippedBounds, x, y);
    });
    Widget* header{};
    if (index < layers_.size())
        layers_[index].interactiveHeader.invoke([&](Widget& w) { header = &w; });
    return header;
}

bool OverlayStack::onMove(const PointerMoveEvent& e, UiContext& c) {
    auto* header = headerAt(e.x, e.y);
    const auto next = header ? WeakRef<Widget>(*header) : WeakRef<Widget>{};
    const auto previous = std::exchange(hoveredHeader_, next);
    previous.invoke([&](Widget& old) {
        if (&old != header && old.visible && old.within(*this)) old.onCancel();
    });
    bool handled = false;
    next.invoke([&](Widget& w) {
        if (w.interactive()) handled = w.onMove(e, c);
    });
    return handled;
}

bool OverlayStack::onPointer(const PointerButtonEvent& e, UiContext& c) {
    auto* w = top();
    if (!w) return false;
    if (!e.pressed || contains(w->bounds, e.x, e.y)) return true;
    auto* header = headerAt(e.x, e.y);
    if (header && header->onPointer(e, c)) return true;
    dismissThrough(c, outsideDismissIndex(layers_, this), true);
    return true;
}

bool OverlayStack::onKey(const KeyEvent& e, UiContext& c) {
    return e.key == Key::Escape && close(c);
}
} // namespace nuski::ui
