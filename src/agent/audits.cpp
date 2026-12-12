#include <nuski/agent/audits.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/scroll_area.h>
#include <nuski/ui/virtual_list.h>

#include <set>

namespace nuski::agent {
namespace {
using namespace ui;
using gfx::DrawList;
using gfx::DrawPrim;
using gfx::PrimKind;
using gfx::SoftwareBackend;

double area(RectF box) {
    return box.empty() ? 0 : double(box.width) * box.height;
}

bool control(const Widget& w) {
    using Role = SemanticRole;
    return w.states.focusable || (w.role >= Role::Button && w.role <= Role::ListItem) ||
           w.role == Role::MenuItem || w.role == Role::NavItem;
}

void siblings(Widget& parent, AuditReport& report) {
    if (dynamic_cast<OverlayStack*>(&parent)) return;
    std::vector<Widget*> seen;
    for (auto& child : parent.children()) {
        if (!child->visible || child->clippedBounds.empty()) continue;
        for (auto* other : seen) {
            double overlap = area(child->clippedBounds.intersected(other->clippedBounds));
            if (overlap > 0)
                report.violations.push_back({"SiblingOverlap", child->semanticId,
                                             "Overlaps " + other->semanticId, overlap, 0});
        }
        seen.push_back(child.get());
    }
}

ScrollArea* scrollParent(Widget& w) {
    for (auto* p = w.parent(); p; p = p->parent())
        if (auto* owner = dynamic_cast<ScrollArea*>(p); owner && owner->maximum() > 0) return owner;
    return nullptr;
}

bool ownsWheel(Widget& w, float delta) {
    if (auto* inner = dynamic_cast<ScrollArea*>(&w)) {
        float edge = delta > 0 ? inner->maximum() : 0;
        return inner->offset() != edge;
    }
    // TextEdit's private viewport uses a 21px line height and 6px vertical
    // insets. Do not change its internal position if the document overflows.
    if (w.role != SemanticRole::TextArea) return false;
    auto lines = 1 + std::count(w.value.begin(), w.value.end(), '\n');
    return lines * 21.f + 12 > w.bounds.height;
}

void probeScroll(Widget& root, UiContext& context, Widget& w, ScrollArea& owner,
                 ScrollEvent event, AuditReport& report) {
    const float before = owner.offset();
    event.deltaY = before < owner.maximum() ? 16 : -16;
    if (ownsWheel(w, event.deltaY)) return;
    context.dispatch(root, event);
    const float delta = owner.offset() - before;
    owner.scrollTo(before);
    if (delta * event.deltaY <= 0)
        report.violations.push_back({"ScrollOwnership", w.semanticId,
                                     "Wheel did not move " + owner.semanticId, delta, event.deltaY});
}

void checkControl(Widget& root, UiContext& context, Widget& w, AuditReport& report) {
    auto* owner = scrollParent(w);
    auto b = w.clippedBounds;
    if (!owner && area(w.bounds) > 0) {
        double fraction = area(b) / area(w.bounds);
        if (fraction < 0.95)
            report.violations.push_back({"UnintendedClipping", w.semanticId,
                                         "Visible fraction below minimum", fraction, 0.95});
    }
    if (b.empty() || !w.within(*root.focusScope())) return;
    ScrollEvent center{b.x + b.width / 2, b.y + b.height / 2};
    if (root.hitTest(center.x, center.y) != &w)
        report.violations.push_back({"HitTargetOcclusion", w.semanticId, "Center hits another widget"});
    else if (owner)
        probeScroll(root, context, w, *owner, center, report);
}

// Rebuild the exact clip chain in a small framebuffer aligned to the glyph.
// Integer translation preserves the original subpixel positions and atlas UVs.
void pushClips(DrawList& tile, const DrawList& frame, unsigned id, RectF region) {
    if (!id) return;
    pushClips(tile, frame, frame.clipParents()[id], region);
    auto c = frame.clips()[id];
    tile.pushClip({c.x0 - region.x, c.y0 - region.y, c.x1 - c.x0, c.y1 - c.y0},
                  {c.r_tl, c.r_tr, c.r_br, c.r_bl});
}

RectF boxOf(const DrawPrim& p) {
    return {p.x0, p.y0, p.x1 - p.x0, p.y1 - p.y0};
}

void appendTile(DrawList& tile, const DrawList& frame, DrawPrim p, RectF region) {
    if (boxOf(p).intersected(region).empty()) return;
    pushClips(tile, frame, p.clip_id, region);
    p.x0 -= region.x;
    p.x1 -= region.x;
    p.y0 -= region.y;
    p.y1 -= region.y;
    if (PrimKind(p.kind) == PrimKind::Capsule) {
        p.p0 -= region.x;
        p.p2 -= region.x;
        p.p1 -= region.y;
        p.p3 -= region.y;
    }
    tile.append(p);
    for (auto id = p.clip_id; id; id = frame.clipParents()[id]) tile.popClip();
}

RectF pixelBounds(RectF b) {
    if (b.empty()) return {};
    return {std::floor(b.x), std::floor(b.y), std::ceil(b.right()) - std::floor(b.x),
            std::ceil(b.bottom()) - std::floor(b.y)};
}

double minimumRatio(const SoftwareBackend& background, const SoftwareBackend& mask, Color ink) {
    auto pixels = background.pixels();
    double minimum = 21;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        if (!mask.pixels()[i + 3]) continue;
        gfx::Rgba8 pixel{pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
        auto bg = Color::fromRgba8(pixel.unpremultiply().pack());
        minimum = std::min(minimum, contrast(blend(ink, bg), bg));
    }
    return minimum;
}

double sample(const DrawList& frame, size_t index, UiContext& c, RectF viewport) {
    auto glyph = frame.prims()[index];
    auto region = pixelBounds(boxOf(glyph).intersected(frame.clipBounds(glyph.clip_id)).intersected(viewport));
    if (region.empty()) return 21;
    constexpr float maxPixels = 64 * 1024 * 1024;
    if (region.width > maxPixels || region.height > maxPixels) return 0;
    SoftwareBackend background, mask;
    if (!background.resize(unsigned(region.width), unsigned(region.height), gfx::FramebufferFormat::RGBA8))
        return 0;
    mask.resize(background.width(), background.height());
    DrawList tile;
    for (const auto& p : frame.prims().first(index))
        if (PrimKind(p.kind) != PrimKind::GlyphMask) appendTile(tile, frame, p, region);
    background.render(tile, c.glyphs.atlas, c.sprites.atlas);
    // Coverage determines where to sample. WCAG compares the intended ink
    // (including its opacity) rather than the antialiased edge color.
    tile.clear();
    auto ink = Color::fromPremultipliedRgba8(glyph.fill_rgba);
    glyph.fill_rgba = 0xffffffffu;
    appendTile(tile, frame, glyph, region);
    mask.render(tile, c.glyphs.atlas, c.sprites.atlas);
    return minimumRatio(background, mask, ink);
}

struct TextTarget {
    std::string id;
    RectF bounds;
    bool largeOrIcon{};
};

using Targets = std::multimap<std::uint32_t, TextTarget>;

TextTarget targetFor(const DrawPrim& glyph, const Targets& targets) {
    auto [first, last] = targets.equal_range(glyph.semantic_id);
    TextTarget best;
    double most = 0;
    for (auto it = first; it != last; ++it) {
        auto& candidate = it->second;
        double overlap = area(candidate.bounds.intersected(boxOf(glyph)));
        if (overlap >= most) {
            most = overlap;
            best = candidate;
        }
    }
    return best;
}

void registerText(const Widget& w, Targets& targets, const UiContext& context) {
    auto* label = dynamic_cast<const Label*>(&w);
    float large = context.font().names().weight >= 700 ? 14.f * 96 / 72 : 24.f;
    bool relaxed = dynamic_cast<const ToolButton*>(&w) || (label && label->fontSize >= large);
    targets.emplace(semanticHash(w.semanticId), TextTarget{w.semanticId, context.physical(w.clippedBounds), relaxed});
    if (auto* list = dynamic_cast<const VirtualList*>(&w)) {
        for (size_t i = 0; i < list->items().size(); ++i) {
            auto box = list->itemBounds(i);
            if (box.y >= w.clippedBounds.bottom()) break;
            if (box.intersected(w.clippedBounds).empty()) continue;
            auto id = list->itemId(i);
            targets.emplace(semanticHash(id), TextTarget{id, context.physical(box), false});
        }
    }
}

void walk(Widget& root, UiContext& context, Widget& w, Targets& targets, AuditReport& report) {
    if (!w.visible) return;
    if (control(w) && w.interactive()) checkControl(root, context, w, report);
    if (w.clippedBounds.empty()) return;
    if (w.textTruncated && !w.allowElide)
        report.violations.push_back({"SilentTruncation", w.semanticId, "Text elided without permission"});
    registerText(w, targets, context);
    siblings(w, report);
    for (auto& child : w.children()) walk(root, context, *child, targets, report);
}

void checkContrast(const DrawList& frame, UiContext& context, RectF viewport,
                   const Targets& targets, AuditReport& report) {
    std::set<std::uint32_t> failed;
    for (size_t i = 0; i < frame.prims().size(); ++i) {
        auto& glyph = frame.prims()[i];
        if (PrimKind(glyph.kind) != PrimKind::GlyphMask) continue;
        auto target = targetFor(glyph, targets);
        bool icon = !(glyph.flags & gfx::StemDarkening);
        double minimum = target.largeOrIcon || icon ? 3.0 : 4.5;
        double ratio = sample(frame, i, context, viewport);
        if (ratio < minimum && failed.insert(glyph.semantic_id).second)
            report.violations.push_back({"DrawListWcagContrast", target.id,
                                         "Insufficient contrast against rendered background", ratio, minimum});
    }
}
} // namespace

AuditReport runAudits(ui::Widget& root, ui::UiContext& context, const gfx::DrawList& frame) {
    AuditReport report;
    Targets targets;
    walk(root, context, root, targets, report);
    checkContrast(frame, context, context.physical(root.bounds), targets, report);
    report.passed = report.violations.empty();
    return report;
}

core::JsonValue AuditReport::toJson() const {
    using Json = core::JsonValue;
    Json::Array issues;
    for (const auto& issue : violations)
        issues.emplace_back(Json::Object{{"audit", issue.audit}, {"semanticId", issue.semanticId},
                                         {"message", issue.message}, {"actual", issue.actual},
                                         {"required", issue.required}});
    return Json::Object{{"passed", passed}, {"violations", std::move(issues)}};
}
} // namespace nuski::agent
