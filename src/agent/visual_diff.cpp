// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/visual_diff.h>
#include <nuski/gfx/painter.h>
#include <nuski/gfx/text_layout.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace nuski::agent {
namespace {
using detail::bridge::Array;
using detail::bridge::Integer;
using detail::bridge::Object;
using detail::bridge::bounds;
using namespace gfx;

bool valid(const Image& image) {
    return image.pixels.size() % 4 == 0 &&
           image.pixels.size() / 4 == std::uint64_t(image.width) * image.height;
}

struct Box {
    unsigned left{}, top{}, right{}, bottom{};
    bool empty() const { return left >= right || top >= bottom; }
    RectF rect() const {
        return {float(left), float(top), float(right - left), float(bottom - top)};
    }
};

Box clipped(const Image& image, RectF r, float scale) {
    if (r.empty() || !std::isfinite(scale) || scale <= 0 ||
        !std::isfinite(r.x) || !std::isfinite(r.y)) return {};
    auto clamp = [](double v, unsigned limit) {
        return static_cast<unsigned>(std::clamp(v, 0.0, double(limit)));
    };
    return {clamp(std::floor(double(r.x) * scale), image.width),
            clamp(std::floor(double(r.y) * scale), image.height),
            clamp(std::ceil((double(r.x) + r.width) * scale), image.width),
            clamp(std::ceil((double(r.y) + r.height) * scale), image.height)};
}

Box markBox(const Image& image, const RefEntry& ref, float scale, bool actionableOnly) {
    if (actionableOnly && !ref.actionable) return {};
    return clipped(image, ref.clippedBounds, scale);
}

std::size_t offset(const Image& image, unsigned x, unsigned y) {
    return (std::size_t(y) * image.width + x) * 4;
}

void paintMask(Image& image, Box b) {
    constexpr std::uint8_t mask[]{0x11, 0x18, 0x27, 0xff};
    for (unsigned y = b.top; y < b.bottom; ++y) {
        auto* out = image.pixels.data() + offset(image, b.left, y);
        for (unsigned x = b.left; x < b.right; ++x) out = std::copy_n(mask, 4, out);
    }
}

// Source is premultiplied. Keep untouched straight-alpha bytes bit-exact.
void composite(Image& image, const DrawList& list, ui::UiContext& context) {
    SoftwareBackend layer;
    if (list.prims().empty() || !layer.resize(image.width, image.height, FramebufferFormat::RGBA8))
        return;
    layer.render(list, context.glyphs.atlas, context.sprites.atlas);
    auto src = layer.pixels();
    auto& dst = image.pixels;
    auto channel = [](unsigned value) {
        return static_cast<std::uint8_t>(std::min(255u, value));
    };
    for (std::size_t i = 0; i < src.size(); i += 4) {
        if (!src[i + 3]) continue;
        const auto back = Rgba8::multiply(dst[i + 3], channel(255u - src[i + 3]));
        dst[i + 3] = channel(src[i + 3] + back);
        for (auto j = i; j < i + 3; ++j)
            dst[j] = Rgba8::divide(channel(src[j] + Rgba8::multiply(dst[j], back)), dst[i + 3]);
    }
}

RectF logical(RectF r, float scale) {
    return {r.x / scale, r.y / scale, r.width / scale, r.height / scale};
}

struct Badge {
    ShapedRun run;
    float px, width, height;

    Badge(ui::UiContext& ctx, std::string_view text, float scale)
        : px(std::clamp(std::round(12 * scale), 10.f, 96.f)) {
        run = TextLayout::shape(text, ctx.glyphs.fonts, px);
        width = std::ceil(float(run.width()) + px);
        height = std::ceil(px * 1.5f);
    }

    RectF place(const Image& image, RectF target, std::span<const RectF> used) const {
        if (width > image.width || height > image.height) return {};
        for (float y : {target.y, target.bottom() - height}) {
            for (float x : {target.x, target.right() - width}) {
                RectF box{std::clamp(x, 0.f, float(image.width) - width),
                          std::clamp(y, 0.f, float(image.height) - height), width, height};
                if (std::ranges::none_of(used, [box](RectF other) {
                    return !box.intersected(other).empty();
                })) return box;
            }
        }
        return {};
    }

    void draw(Painter& painter, ui::UiContext& ctx, RectF box, Rgba8 color) const {
        painter.drawRoundedRect(box, CornerRadii::uniform(height / 2), color, 1, {255, 255, 255, 255});
        auto m = ctx.glyphs.fonts.primary().metrics();
        float offset = m.units_per_em ? (m.ascent + m.descent) * px / m.units_per_em : px;
        float baseline = box.y + (height + offset) / 2;
        const auto missing = ctx.glyphs.missingGlyphs;
        ctx.glyphs.draw(painter, run, box.x + px / 2, baseline, px, {255, 255, 255});
        ctx.glyphs.missingGlyphs = missing;
    }
};

constexpr Rgba8 blue{16, 68, 190, 255};

void outline(Painter& painter, RectF r, Rgba8 color, float scale) {
    float line = std::max(1.f, std::round(scale));
    painter.strokeRoundedRect(r, {}, 3 * line, {255, 255, 255, 255});
    painter.strokeRoundedRect(r, {}, 2 * line, color);
}

struct AuditTag {
    std::string_view text;
    Rgba8 color;
};

AuditTag tagFor(std::string_view audit) {
    if (audit.find("Contrast") != audit.npos) return {"Aa", {132, 31, 160, 255}};
    if (audit.find("Target") != audit.npos) return {"size", {148, 65, 0, 255}};
    if (audit.find("Overlap") != audit.npos) return {"over", {184, 18, 52, 255}};
    return {"!", {173, 25, 25, 255}};
}

RectF united(RectF a, RectF b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    float x = std::min(a.x, b.x), y = std::min(a.y, b.y);
    return {x, y, std::max(a.right(), b.right()) - x, std::max(a.bottom(), b.bottom()) - y};
}
} // namespace

gfx::Image copyUnpremultipliedRgba(const gfx::SoftwareBackend& backend) {
    auto bytes = backend.pixels();
    Image result{backend.width(), backend.height(), {bytes.begin(), bytes.end()}};
    for (std::size_t i = 0; i < bytes.size(); i += 4) {
        for (auto j = i; j < i + 3; ++j)
            result.pixels[j] = Rgba8::divide(bytes[j], bytes[i + 3]);
        if (backend.format() == FramebufferFormat::BGRA8)
            std::swap(result.pixels[i], result.pixels[i + 2]);
    }
    return result;
}

std::size_t maskSensitivePixels(Image& image, const ui::SemanticSnapshot& snapshot,
                                float scale, bool maskSensitiveNodes) {
    if (!valid(image)) return 0;
    std::size_t count = 0;
    for (const auto& node : snapshot.nodes) {
        if (!(node.text && node.text->password) && !(maskSensitiveNodes && node.sensitive)) continue;
        auto box = clipped(image, node.clippedBounds, scale);
        if (box.empty()) continue;
        paintMask(image, box);
        ++count;
    }
    return count;
}

std::optional<Image> cropRgba(const Image& image, RectF r, float scale) {
    auto b = clipped(image, r, scale);
    if (b.empty() || !valid(image)) return {};
    Image out{b.right - b.left, b.bottom - b.top, {}};
    const auto stride = std::size_t(out.width) * 4;
    out.pixels.resize(stride * out.height);
    for (unsigned y = 0; y < out.height; ++y)
        std::copy_n(image.pixels.data() + offset(image, b.left, b.top + y), stride,
                    out.pixels.data() + stride * y);
    return out;
}

std::vector<SomMark> renderSomOverlay(Image& image, const std::vector<RefEntry>& refs,
                                      ui::UiContext& ctx, float scale, std::size_t maxMarks) {
    if (!valid(image)) return {};
    DrawList list;
    Painter painter(list);
    std::vector<SomMark> marks;
    std::vector<RectF> used;
    std::vector<Badge> badges;
    const bool actionable = std::ranges::any_of(refs, [&](const auto& r) {
        return !markBox(image, r, scale, true).empty();
    });
    for (const auto& r : refs) {
        if (marks.size() >= std::min<std::size_t>(maxMarks, 24)) break;
        auto box = markBox(image, r, scale, actionable);
        if (box.empty()) continue;
        Badge badge(ctx, r.ref, scale);
        auto pill = badge.place(image, box.rect(), used);
        if (pill.empty()) continue;
        outline(painter, box.rect(), blue, scale);
        used.push_back(pill);
        badges.push_back(std::move(badge));
        marks.push_back({r.ref, r.nodeId, r.semanticId, r.role, logical(box.rect(), scale),
                         logical(pill, scale)});
    }
    for (std::size_t i = 0; i < badges.size(); ++i) badges[i].draw(painter, ctx, used[i], blue);
    composite(image, list, ctx);
    return marks;
}

std::size_t renderAuditOverlay(Image& image, const AuditReport& report,
                               ui::UiContext& ctx, float scale) {
    if (!valid(image)) return 0;
    DrawList list;
    Painter painter(list);
    std::vector<RectF> used;
    std::size_t count = 0;
    for (const auto& issue : report.violations) {
        auto tag = tagFor(issue.audit);
        for (auto r : {issue.bounds, issue.relatedBounds}) {
            auto b = clipped(image, r, scale);
            if (b.empty()) continue;
            outline(painter, b.rect(), tag.color, scale);
            Badge badge(ctx, tag.text, scale);
            auto pill = badge.place(image, b.rect(), used);
            if (!pill.empty()) {
                used.push_back(pill);
                badge.draw(painter, ctx, pill, tag.color);
            }
            ++count;
        }
    }
    composite(image, list, ctx);
    return count;
}

namespace {
unsigned pixelDelta(const Image& a, const Image& b, std::size_t i) {
    unsigned delta = 0;
    for (auto j = i; j < i + 4; ++j)
        delta = std::max(delta, unsigned(std::abs(int(a.pixels[j]) - b.pixels[j])));
    return delta;
}

void highlight(Image& image, std::size_t i, bool changed) {
    if (changed) {
        constexpr std::uint8_t red[]{255, 0, 0, 255};
        std::copy_n(red, 4, image.pixels.data() + i);
    } else {
        for (auto j = i; j < i + 3; ++j) image.pixels[j] /= 3;
    }
}

// Avoid allocating a potentially enormous union of two thin viewports.
void dimensionChange(ImageDiffResult& out, const Image& before, const Image& after) {
    out.dimensionMismatch = true;
    out.totalPixels = std::max<std::uint64_t>(out.totalPixels, before.pixels.size() / 4);
    out.changedPixels = out.totalPixels;
    out.diffBounds = {0, 0, float(std::max(before.width, after.width)),
                      float(std::max(before.height, after.height))};
    out.maxChannelDelta = 255;
    if (out.diffImage)
        for (std::size_t i = 0; i < after.pixels.size(); i += 4) highlight(*out.diffImage, i, true);
}

void comparePixels(ImageDiffResult& out, const Image& before, const Image& after,
                   unsigned channelTolerance) {
    for (std::size_t i = 0; i < after.pixels.size(); i += 4) {
        const unsigned delta = pixelDelta(before, after, i);
        out.maxChannelDelta = std::max(out.maxChannelDelta, delta);
        if (out.diffImage) highlight(*out.diffImage, i, delta > channelTolerance);
        if (delta <= channelTolerance) continue;
        ++out.changedPixels;
        out.diffBounds = united(out.diffBounds,
            {float(i / 4 % after.width), float(i / 4 / after.width), 1, 1});
    }
}

bool identicalDrawLists(const DrawDiffResult& diff) {
    return diff.beforePrimCount == diff.afterPrimCount && diff.added.empty() &&
           diff.removed.empty() && diff.changed.empty();
}

bool sameSummary(const DrawNodeSummary& a, const DrawNodeSummary& b) {
    return a.semanticId == b.semanticId && a.primCount == b.primCount &&
           a.glyphCount == b.glyphCount && a.bounds.x == b.bounds.x && a.bounds.y == b.bounds.y &&
           a.bounds.width == b.bounds.width && a.bounds.height == b.bounds.height;
}

Array summariesJson(const std::vector<DrawNodeSummary>& summaries) {
    Array result;
    for (const auto& s : summaries)
        result.emplace_back(Object{{"nodeId", std::to_string(s.nodeId)}, {"semanticId", s.semanticId},
                                   {"primCount", Integer(s.primCount)}, {"glyphCount", Integer(s.glyphCount)},
                                   {"bounds", bounds(s.bounds)}});
    return result;
}
} // namespace

ImageDiffResult compareImages(const Image& before, const Image& after, bool generateDiffImage,
                              unsigned channelTolerance) {
    ImageDiffResult out;
    if (!valid(before) || !valid(after)) {
        out.identical = false;
        return out;
    }
    out.totalPixels = after.pixels.size() / 4;
    if (generateDiffImage) out.diffImage = after;
    if (before.width != after.width || before.height != after.height)
        dimensionChange(out, before, after);
    else
        comparePixels(out, before, after, channelTolerance);
    out.identical = !out.dimensionMismatch && out.changedPixels == 0;
    if (out.totalPixels) out.changedFraction = double(out.changedPixels) / double(out.totalPixels);
    return out;
}

core::JsonValue ImageDiffResult::toJson() const {
    return Object{{"identical", identical}, {"dimensionMismatch", dimensionMismatch},
                  {"changedPixels", Integer(changedPixels)}, {"totalPixels", Integer(totalPixels)},
                  {"changedFraction", changedFraction}, {"maxChannelDelta", Integer(maxChannelDelta)},
                  {"diffBounds", bounds(diffBounds)}};
}

std::vector<DrawNodeSummary> summarizeDrawList(const DrawList& list, const ui::UiContext& ctx) {
    std::vector<DrawNodeSummary> result;
    std::unordered_map<ui::NodeId, std::size_t> indices;
    for (const auto& prim : list.prims()) {
        const auto* id = ctx.frameSemanticId(prim.semantic_id);
        if (!id) continue;
        auto [it, added] = indices.try_emplace(id->nodeId, result.size());
        if (added) result.push_back({id->nodeId, id->semanticId});
        auto& s = result[it->second];
        ++s.primCount;
        if (prim.kind == std::uint8_t(PrimKind::GlyphMask) && !(prim.flags & PathMask))
            ++s.glyphCount;
        s.bounds = united(s.bounds, {prim.x0, prim.y0, prim.x1 - prim.x0, prim.y1 - prim.y0});
    }
    return result;
}

DrawDiffResult diffDrawLists(const DrawList& before, const ui::UiContext& beforeCtx,
                             const DrawList& after, const ui::UiContext& afterCtx) {
    return diffDrawLists(summarizeDrawList(before, beforeCtx), summarizeDrawList(after, afterCtx),
                         before.prims().size(), after.prims().size());
}

DrawDiffResult diffDrawLists(const std::vector<DrawNodeSummary>& before,
                             const std::vector<DrawNodeSummary>& after,
                             std::size_t beforePrims, std::size_t afterPrims) {
    DrawDiffResult diff;
    diff.beforePrimCount = beforePrims;
    diff.afterPrimCount = afterPrims;
    std::unordered_map<ui::NodeId, const DrawNodeSummary*> old;
    for (const auto& s : before) old.emplace(s.nodeId, &s);
    for (const auto& s : after) {
        auto it = old.find(s.nodeId);
        if (it == old.end()) {
            diff.added.push_back(s);
            continue;
        }
        if (!sameSummary(*it->second, s)) diff.changed.push_back(s);
        old.erase(it);
    }
    for (const auto& s : before)
        if (old.contains(s.nodeId)) diff.removed.push_back(s);
    diff.identical = identicalDrawLists(diff);
    return diff;
}

core::JsonValue DrawDiffResult::toJson() const {
    return Object{{"identical", identical}, {"beforePrimCount", Integer(beforePrimCount)},
                  {"afterPrimCount", Integer(afterPrimCount)}, {"added", summariesJson(added)},
                  {"removed", summariesJson(removed)}, {"changed", summariesJson(changed)}};
}

std::size_t CheckpointStore::bytes() const noexcept {
    std::size_t total = 0;
    for (const auto& entry : entries_) total += entry.pngBytes.size();
    return total;
}

const CheckpointStore::Entry* CheckpointStore::get(std::string_view id) {
    auto it = std::ranges::find(entries_, id, &Entry::id);
    if (it == entries_.end()) return nullptr;
    entries_.splice(entries_.begin(), entries_, it);
    return &entries_.front();
}

const CheckpointStore::Entry* CheckpointStore::put(Entry entry) {
    if (entry.pngBytes.empty() || entry.pngBytes.size() > maxBytes) return nullptr;
    if (entry.id.empty()) {
        do {
            entry.id = "cp-" + std::to_string(nextId_++);
        } while (std::ranges::find(entries_, entry.id, &Entry::id) != entries_.end());
    }
    auto old = std::ranges::find(entries_, entry.id, &Entry::id);
    entries_.push_front(std::move(entry));
    if (old != entries_.end()) entries_.erase(old);
    while (size() > maxEntries || bytes() > maxBytes) entries_.pop_back();
    return &entries_.front();
}

std::string encodeBase64(std::span<const std::uint8_t> data) {
    constexpr char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        unsigned bits = unsigned(data[i]) << 16;
        if (i + 1 < data.size()) bits |= unsigned(data[i + 1]) << 8;
        if (i + 2 < data.size()) bits |= data[i + 2];
        result += chars[bits >> 18];
        result += chars[(bits >> 12) & 63];
        result += i + 1 < data.size() ? chars[(bits >> 6) & 63] : '=';
        result += i + 2 < data.size() ? chars[bits & 63] : '=';
    }
    return result;
}

} // namespace nuski::agent
