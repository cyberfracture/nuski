#include <nuski/agent/audits.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/scroll_area.h>
#include <nuski/ui/virtual_list.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <span>
#include <unordered_map>
#include <unordered_set>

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

bool interactiveRole(SemanticRole role) {
    using Role = SemanticRole;
    static constexpr Role roles[]{
        Role::Button,   Role::Toggle,   Role::CheckBox, Role::Radio,    Role::Segmented,
        Role::ComboBox, Role::TextInput, Role::TextArea, Role::List,    Role::ListItem,
        Role::MenuItem, Role::NavItem,  Role::Slider,   Role::Tab,      Role::Table,
        Role::TableRow, Role::Tree,     Role::TreeItem, Role::SpinBox,
    };
    return std::find(std::begin(roles), std::end(roles), role) != std::end(roles);
}

bool control(const Widget& w) {
    return w.states.focusable || interactiveRole(w.role);
}

bool excludedTargetRole(SemanticRole role) {
    using Role = SemanticRole;
    static constexpr Role excluded[]{Role::Window,    Role::Panel,      Role::Label,
                                     Role::ScrollArea, Role::List,      Role::Dialog,
                                     Role::ProgressBar, Role::TabList,  Role::Splitter,
                                     Role::Image,     Role::Alert,      Role::Table,
                                     Role::TableCell, Role::Tree,       Role::MenuBar,
                                     Role::ToolBar,   Role::StatusBar,  Role::Breadcrumb,
                                     Role::RichText};
    return std::find(std::begin(excluded), std::end(excluded), role) != std::end(excluded);
}

bool containerHitRole(SemanticRole role) {
    using Role = SemanticRole;
    static constexpr Role roles[]{Role::ScrollArea, Role::List,    Role::TabList,
                                  Role::Splitter,   Role::Table,   Role::Tree,
                                  Role::Menu,       Role::MenuBar, Role::ToolBar,
                                  Role::Breadcrumb};
    return std::find(std::begin(roles), std::end(roles), role) != std::end(roles);
}

bool targetSizedControl(const Widget& w) {
    return control(w) && !excludedTargetRole(w.role) && !dynamic_cast<const Divider*>(&w);
}

void siblings(Widget& parent, AuditReport& report) {
    if (dynamic_cast<OverlayStack*>(&parent)) return;
    std::vector<Widget*> seen;
    for (auto& child : parent.children()) {
        if (!child->visible || child->isDevToolsOverlay || child->clippedBounds.empty()) continue;
        for (auto* other : seen) {
            double overlap = area(child->clippedBounds.intersected(other->clippedBounds));
            if (overlap > 0)
                report.violations.push_back({"SiblingOverlap", child->semanticId,
                                             "Overlaps " + other->semanticId, overlap, 0,
                                             child->nodeId(), child->clippedBounds});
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
    return w.canConsumeScroll(0.f, delta);
}

Widget* resolveWeak(WeakRef<Widget> ref) {
    Widget* ptr{};
    ref.invoke([&](Widget& w) { ptr = &w; });
    return ptr;
}

void restoreHover(Widget& root, UiContext& context, Widget* saved) {
    if (context.hovered() == saved) return;
    if (!saved) {
        context.dispatch(root, PointerMoveEvent{-1e9f, -1e9f});
        return;
    }
    auto b = saved->clippedBounds;
    if (b.empty()) return;
    float cx = b.x + b.width / 2, cy = b.y + b.height / 2;
    if (root.hitTest(cx, cy) == saved) context.dispatch(root, PointerMoveEvent{cx, cy});
}

void probeScroll(Widget& root, UiContext& context, Widget& w, ScrollArea& owner,
                 ScrollEvent event, AuditReport& report) {
    const float before = owner.offset();
    event.deltaY = before < owner.maximum() ? 16 : -16;
    if (ownsWheel(w, event.deltaY)) return;
    auto* hovered = context.hovered();
    WeakRef<Widget> savedHover = hovered ? WeakRef<Widget>(*hovered) : WeakRef<Widget>{};
    context.dispatch(root, event);
    const float delta = owner.offset() - before;
    owner.scrollTo(before);
    restoreHover(root, context, resolveWeak(savedHover));
    if (delta * event.deltaY <= 0)
        report.violations.push_back({"ScrollOwnership", w.semanticId,
                                     "Wheel did not move " + owner.semanticId, delta, event.deltaY,
                                     w.nodeId(), w.clippedBounds});
}

void checkMinTargetSize(const Widget& w, AuditReport& report) {
    if (!targetSizedControl(w)) return;
    if (w.bounds.width >= 24.f && w.bounds.height >= 24.f) return;
    double actual = std::min(double(w.bounds.width), double(w.bounds.height));
    report.violations.push_back({"MinTargetSize", w.semanticId,
                                 "Interactive target below 24x24 logical pixels", actual, 24.0,
                                 w.nodeId(), w.bounds});
}

bool centerOccluded(const Widget& w, const Widget* hit) {
    if (hit == &w) return false;
    return !(containerHitRole(w.role) && hit && hit->within(w));
}

void checkControl(Widget& root, UiContext& context, Widget& w, AuditReport& report) {
    checkMinTargetSize(w, report);
    auto* owner = scrollParent(w);
    auto b = w.clippedBounds;
    if (!owner && area(w.bounds) > 0) {
        double fraction = area(b) / area(w.bounds);
        if (fraction < 0.95)
            report.violations.push_back({"UnintendedClipping", w.semanticId,
                                         "Visible fraction below minimum", fraction, 0.95,
                                         w.nodeId(), b});
    }
    if (b.empty() || !w.within(*root.focusScope())) return;
    ScrollEvent center{b.x + b.width / 2, b.y + b.height / 2};
    auto* hit = root.hitTest(center.x, center.y);
    if (centerOccluded(w, hit))
        report.violations.push_back({"HitTargetOcclusion", w.semanticId,
                                     "Center hits another widget", 0, 0, w.nodeId(), b});
    else if (owner && hit == &w)
        probeScroll(root, context, w, *owner, center, report);
}

// Rebuild the exact clip chain in a small framebuffer aligned to the region.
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

RectF primRegion(const DrawList& frame, const DrawPrim& p, RectF canvas) {
    auto b = boxOf(p).intersected(frame.clipBounds(p.clip_id));
    if (b.empty()) return {};
    float x0 = std::clamp(std::floor(b.x - 0.5f), canvas.x, canvas.right());
    float y0 = std::clamp(std::floor(b.y - 0.5f), canvas.y, canvas.bottom());
    float x1 = std::clamp(std::ceil(b.right() + 0.5f), canvas.x, canvas.right());
    float y1 = std::clamp(std::ceil(b.bottom() + 0.5f), canvas.y, canvas.bottom());
    return {x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0)};
}

void blendPixel(std::uint8_t* dst, const std::uint8_t* src) {
    const std::uint8_t sa = src[3];
    if (sa == 0) return;
    if (sa == 255) {
        std::copy_n(src, 4, dst);
        return;
    }
    const std::uint8_t inv = static_cast<std::uint8_t>(255 - sa);
    for (int c = 0; c < 4; ++c) {
        unsigned v = unsigned(src[c]) + gfx::Rgba8::multiply(dst[c], inv);
        dst[c] = static_cast<std::uint8_t>(std::min(255u, v));
    }
}

void compositeTile(std::vector<std::uint8_t>& bg, RectF canvas, const SoftwareBackend& tile, RectF region) {
    const auto cw = static_cast<size_t>(canvas.width);
    const auto rx = static_cast<size_t>(region.x - canvas.x);
    const auto ry = static_cast<size_t>(region.y - canvas.y);
    const auto tw = tile.width();
    const auto th = tile.height();
    const auto src = tile.pixels();
    for (unsigned y = 0; y < th; ++y) {
        auto* dstRow = bg.data() + ((ry + y) * cw + rx) * 4;
        const auto* srcRow = src.data() + (size_t(y) * tw) * 4;
        for (unsigned x = 0; x < tw; ++x) blendPixel(dstRow + x * 4, srcRow + x * 4);
    }
}

std::uint32_t packPixel(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

void fillPixelSpan(std::uint8_t* dst, std::size_t count, std::uint32_t rgba) {
    const std::array<std::uint8_t, 4> px{
        static_cast<std::uint8_t>(rgba), static_cast<std::uint8_t>(rgba >> 8),
        static_cast<std::uint8_t>(rgba >> 16), static_cast<std::uint8_t>(rgba >> 24)};
    for (std::size_t i = 0; i < count; ++i, dst += 4) std::copy_n(px.data(), 4, dst);
}

struct ContrastMemo {
    std::uint32_t inkRgba{};
    std::uint32_t bgRgba{};
    double ratio{};
    bool valid{};

    double evaluate(std::uint32_t inkPremul, Color ink, std::uint32_t bgPremul) {
        if (valid && inkRgba == inkPremul && bgRgba == bgPremul) return ratio;
        const auto back = Color::fromRgba8(gfx::Rgba8::unpack(bgPremul).unpremultiply().pack());
        inkRgba = inkPremul;
        bgRgba = bgPremul;
        ratio = contrast(blend(ink, back), back);
        valid = true;
        return ratio;
    }
};

enum class BgState { Transparent, UniformColor, Materialized };

struct PixelBox {
    int x0{}, y0{}, x1{}, y1{};
    bool empty() const { return x0 >= x1 || y0 >= y1; }
    std::size_t pixels() const { return empty() ? 0 : std::size_t(x1 - x0) * std::size_t(y1 - y0); }
};

struct ContrastCanvas {
    RectF canvas{};
    unsigned cw{};
    unsigned ch{};
    BgState state{BgState::Transparent};
    std::uint32_t uniformPixel{};
    std::vector<std::uint8_t> bg{};
    DrawList tileList{};
    SoftwareBackend tile{};
    std::vector<std::size_t> pending{};
    ContrastMemo memo{};
};

int clipEdge(float value, unsigned limit) {
    return static_cast<int>(std::clamp(std::ceil(double(value) - 0.5), 0.0, double(limit)));
}

RectF uniteRects(RectF a, RectF b) {
    const float x0 = std::min(a.x, b.x);
    const float y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.right(), b.right());
    const float y1 = std::max(a.bottom(), b.bottom());
    return {x0, y0, x1 - x0, y1 - y0};
}

bool coversCanvas(RectF box, RectF canvas) {
    return box.x <= canvas.x && box.y <= canvas.y &&
           box.right() >= canvas.right() && box.bottom() >= canvas.bottom();
}

bool primCoversCanvas(const DrawPrim& p, RectF canvas) {
    return p.x0 <= canvas.x && p.y0 <= canvas.y && p.x1 >= canvas.right() && p.y1 >= canvas.bottom();
}

bool clipCoversCanvas(const DrawList& frame, std::uint16_t clipId, RectF canvas) {
    if (clipId == 0) return true;
    if (frame.clipHasRoundedAncestor(clipId)) return false;
    return coversCanvas(frame.clipBounds(clipId), canvas);
}

bool hasZeroRadii(const DrawPrim& p) {
    return p.p0 == 0.f && p.p1 == 0.f && p.p2 == 0.f && p.p3 == 0.f;
}

bool safeRectBounds(const DrawPrim& p) {
    for (float v : {p.x0, p.y0, p.x1, p.y1, p.p0, p.p1, p.p2, p.p3})
        if (!std::isfinite(v) || std::abs(v) > 65536.f) return false;
    return p.x1 > p.x0 && p.y1 > p.y0;
}

bool isSolidOpaqueFill(const DrawPrim& p) {
    return PrimKind(p.kind) == PrimKind::RoundedRect && p.param_8_8 == 0 &&
           (p.flags & gfx::VerticalGradient) == 0 && (p.fill_rgba >> 24) == 255 &&
           safeRectBounds(p);
}

bool isOutlineOnlyRect(const DrawPrim& p) {
    return PrimKind(p.kind) == PrimKind::RoundedRect && p.fill_rgba == 0 &&
           p.param_8_8 != 0 && (p.flags & gfx::VerticalGradient) == 0 && safeRectBounds(p);
}

bool isNoopRect(const DrawPrim& p) {
    if (PrimKind(p.kind) != PrimKind::RoundedRect || (p.flags & gfx::VerticalGradient) != 0)
        return false;
    return p.fill_rgba == 0 && (p.param_8_8 == 0 || p.aux_rgba == 0);
}

bool isIntegerAligned(const DrawPrim& p) {
    return std::floor(p.x0) == p.x0 && std::floor(p.y0) == p.y0 &&
           std::floor(p.x1) == p.x1 && std::floor(p.y1) == p.y1;
}

bool isFullCanvasOpaqueRect(const DrawList& frame, const DrawPrim& p, RectF canvas) {
    return isSolidOpaqueFill(p) && hasZeroRadii(p) && primCoversCanvas(p, canvas) &&
           clipCoversCanvas(frame, p.clip_id, canvas);
}

bool isTranslucentPrim(const DrawPrim& p) {
    return PrimKind(p.kind) != PrimKind::RoundedRect || p.param_8_8 != 0 ||
           (p.flags & gfx::VerticalGradient) != 0 || (p.fill_rgba >> 24) < 255;
}

void materializeBg(ContrastCanvas& cc) {
    if (cc.state == BgState::Materialized) return;
    const std::size_t pixels = std::size_t(cc.cw) * cc.ch;
    cc.bg.resize(pixels * 4);
    if (cc.state == BgState::Transparent || cc.uniformPixel == 0)
        std::fill(cc.bg.begin(), cc.bg.end(), std::uint8_t{0});
    else
        fillPixelSpan(cc.bg.data(), pixels, cc.uniformPixel);
    cc.state = BgState::Materialized;
}

void fillBgBox(ContrastCanvas& cc, PixelBox localBox, std::uint32_t rgba) {
    if (localBox.empty()) return;
    const auto span = static_cast<std::size_t>(localBox.x1 - localBox.x0);
    for (int y = localBox.y0; y < localBox.y1; ++y) {
        auto* row = cc.bg.data() + (std::size_t(y) * cc.cw + std::size_t(localBox.x0)) * 4;
        fillPixelSpan(row, span, rgba);
    }
}

PixelBox clipLocalBox(const DrawList& frame, std::uint16_t clipId, RectF canvas,
                      unsigned cw, unsigned ch) {
    if (clipId == 0) return {0, 0, static_cast<int>(cw), static_cast<int>(ch)};
    const auto cb = frame.clipBounds(clipId);
    return {clipEdge(cb.x - canvas.x, cw), clipEdge(cb.y - canvas.y, ch),
            clipEdge(cb.right() - canvas.x, cw), clipEdge(cb.bottom() - canvas.y, ch)};
}

PixelBox intersectBoxes(PixelBox a, PixelBox b) {
    return {std::max(a.x0, b.x0), std::max(a.y0, b.y0),
            std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}

PixelBox regionLocalBox(RectF region, RectF canvas) {
    return {static_cast<int>(region.x - canvas.x), static_cast<int>(region.y - canvas.y),
            static_cast<int>(region.right() - canvas.x), static_cast<int>(region.bottom() - canvas.y)};
}

PixelBox insetLocalBox(const DrawPrim& p, float margin, RectF canvas) {
    return {static_cast<int>(std::ceil(p.x0 + margin - canvas.x)),
            static_cast<int>(std::ceil(p.y0 + margin - canvas.y)),
            static_cast<int>(std::floor(p.x1 - margin - canvas.x)),
            static_cast<int>(std::floor(p.y1 - margin - canvas.y))};
}

void renderTileBatch(const DrawList& frame, std::span<const std::size_t> indices, RectF region,
                     const UiContext& context, ContrastCanvas& cc) {
    if (indices.empty() || region.empty()) return;
    if (!cc.tile.resize(unsigned(region.width), unsigned(region.height),
                        gfx::FramebufferFormat::RGBA8))
        return;
    cc.tileList.clear();
    const auto prims = frame.prims();
    for (const auto idx : indices) appendTile(cc.tileList, frame, prims[idx], region);
    cc.tile.render(cc.tileList, context.glyphs.atlas, context.sprites.atlas);
    compositeTile(cc.bg, cc.canvas, cc.tile, region);
}

void renderStripsAround(const DrawList& frame, std::size_t primIdx, RectF region,
                        PixelBox innerLocal, const UiContext& context, ContrastCanvas& cc) {
    const float gx0 = cc.canvas.x + float(innerLocal.x0);
    const float gy0 = cc.canvas.y + float(innerLocal.y0);
    const float gx1 = cc.canvas.x + float(innerLocal.x1);
    const float gy1 = cc.canvas.y + float(innerLocal.y1);
    const std::array<RectF, 4> strips{
        RectF{region.x, region.y, region.width, gy0 - region.y},
        RectF{region.x, gy1, region.width, region.bottom() - gy1},
        RectF{region.x, gy0, gx0 - region.x, gy1 - gy0},
        RectF{gx1, gy0, region.right() - gx1, gy1 - gy0},
    };
    const std::array<std::size_t, 1> single{primIdx};
    for (const auto strip : strips) renderTileBatch(frame, single, strip, context, cc);
}

struct TileBatch {
    std::vector<std::size_t> indices;
    RectF region{};
    double primArea{};
    bool hasTranslucent{};

    void flush(const DrawList& frame, const UiContext& context, ContrastCanvas& cc) {
        if (indices.empty()) return;
        renderTileBatch(frame, indices, region, context, cc);
        indices.clear();
        region = {};
        primArea = 0;
        hasTranslucent = false;
    }

    void add(std::size_t idx, RectF next, const DrawList& frame, const UiContext& context,
             ContrastCanvas& cc);
};

bool shouldSplitBatch(const TileBatch& batch, RectF next) {
    if (batch.indices.empty()) return false;
    if (batch.hasTranslucent && !batch.region.intersected(next).empty()) return true;
    const double mergedArea = area(uniteRects(batch.region, next));
    return mergedArea > 65536.0 && mergedArea > (batch.primArea + area(next)) * 1.5;
}

void TileBatch::add(std::size_t idx, RectF next, const DrawList& frame, const UiContext& context,
                    ContrastCanvas& cc) {
    if (shouldSplitBatch(*this, next)) flush(frame, context, cc);
    region = indices.empty() ? next : uniteRects(region, next);
    primArea += area(next);
    hasTranslucent = hasTranslucent || isTranslucentPrim(frame.prims()[idx]);
    indices.push_back(idx);
}

bool tryFastRect(const DrawList& frame, std::size_t primIdx, RectF region, TileBatch& batch,
                 const UiContext& context, ContrastCanvas& cc) {
    const auto& p = frame.prims()[primIdx];
    const auto regBox = regionLocalBox(region, cc.canvas);
    if (isSolidOpaqueFill(p) && !frame.clipHasRoundedAncestor(p.clip_id)) {
        const auto clipBox = intersectBoxes(
            regBox, clipLocalBox(frame, p.clip_id, cc.canvas, cc.cw, cc.ch));
        if (hasZeroRadii(p) && isIntegerAligned(p)) {
            batch.flush(frame, context, cc);
            fillBgBox(cc, intersectBoxes(clipBox, insetLocalBox(p, 0.f, cc.canvas)), p.fill_rgba);
            return true;
        }
        const float margin = std::max({0.f, p.p0, p.p1, p.p2, p.p3}) + 1.f;
        const auto inner = intersectBoxes(clipBox, insetLocalBox(p, margin, cc.canvas));
        if (inner.pixels() >= 4096) {
            batch.flush(frame, context, cc);
            fillBgBox(cc, inner, p.fill_rgba);
            renderStripsAround(frame, primIdx, region, inner, context, cc);
            return true;
        }
    }
    if (isOutlineOnlyRect(p)) {
        const float margin = std::max({0.f, p.p0, p.p1, p.p2, p.p3, p.param_8_8 / 256.f}) + 1.f;
        const auto inner = intersectBoxes(regBox, insetLocalBox(p, margin, cc.canvas));
        if (inner.pixels() >= 4096) {
            batch.flush(frame, context, cc);
            renderStripsAround(frame, primIdx, region, inner, context, cc);
            return true;
        }
    }
    return false;
}

void flushPending(const DrawList& frame, const UiContext& context, ContrastCanvas& cc) {
    if (cc.pending.empty()) return;
    materializeBg(cc);
    TileBatch batch;
    for (const auto idx : cc.pending) {
        const auto region = primRegion(frame, frame.prims()[idx], cc.canvas);
        if (region.empty()) continue;
        if (tryFastRect(frame, idx, region, batch, context, cc)) continue;
        batch.add(idx, region, frame, context, cc);
    }
    batch.flush(frame, context, cc);
    cc.pending.clear();
}

bool validGlyphBox(const DrawPrim& g) {
    return std::isfinite(g.x0) && std::isfinite(g.y0) &&
           std::isfinite(g.x1) && std::isfinite(g.y1) &&
           g.x1 > g.x0 && g.y1 > g.y0;
}

bool canDirectSampleGlyph(const DrawList& frame, const DrawPrim& glyph,
                          const gfx::SkylineAtlas& atlas, RectF region) {
    if (frame.clipHasRoundedAncestor(glyph.clip_id) || atlas.format() != gfx::AtlasFormat::R8)
        return false;
    return region.width <= 8388608.f && region.height <= 8388608.f && validGlyphBox(glyph);
}

struct GlyphSampleBox {
    float gx0{}, gy0{}, gw{}, gh{};
    int left{}, right{}, top{}, bottom{};
    bool empty() const { return left >= right || top >= bottom; }
};

GlyphSampleBox computeGlyphSampleBox(const DrawList& frame, const DrawPrim& glyph, RectF region) {
    const float gx0 = glyph.x0 - region.x;
    const float gx1 = glyph.x1 - region.x;
    const float gy0 = glyph.y0 - region.y;
    const float gy1 = glyph.y1 - region.y;
    const float gw = gx1 - gx0;
    const float gh = gy1 - gy0;
    if (!(gw > 0.f && gh > 0.f)) return {};
    const auto mw = static_cast<unsigned>(region.width);
    const auto mh = static_cast<unsigned>(region.height);
    int left = clipEdge(gx0, mw), right = clipEdge(gx1, mw);
    int top = clipEdge(gy0, mh), bottom = clipEdge(gy1, mh);
    if (glyph.clip_id != 0) {
        const auto cb = frame.clipBounds(glyph.clip_id);
        left = std::max(left, clipEdge(cb.x - region.x, mw));
        right = std::min(right, clipEdge(cb.right() - region.x, mw));
        top = std::max(top, clipEdge(cb.y - region.y, mh));
        bottom = std::min(bottom, clipEdge(cb.bottom() - region.y, mh));
    }
    return {gx0, gy0, gw, gh, left, right, top, bottom};
}

std::uint8_t lerpByte(std::uint8_t a, std::uint8_t b, unsigned t) {
    return static_cast<std::uint8_t>((a * (256 - t) + b * t + 128) / 256);
}

std::uint8_t sampleR8Bilinear(std::span<const std::uint8_t> pixels, unsigned size, float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y)) return 0;
    const float maxTex = float(size - 1);
    const float cx = std::clamp(x - 0.5f, 0.0f, maxTex);
    const float cy = std::clamp(y - 0.5f, 0.0f, maxTex);
    const auto x0 = unsigned(cx), y0 = unsigned(cy);
    const auto x1 = std::min(x0 + 1, size - 1), y1 = std::min(y0 + 1, size - 1);
    const auto u = unsigned((cx - x0) * 256 + 0.5f), v = unsigned((cy - y0) * 256 + 0.5f);
    const auto row0 = std::size_t(y0) * size;
    const auto row1 = std::size_t(y1) * size;
    return lerpByte(lerpByte(pixels[row0 + x0], pixels[row0 + x1], u),
                    lerpByte(pixels[row1 + x0], pixels[row1 + x1], u), v);
}

double sampleGlyphNearest(const DrawPrim& glyph, const GlyphSampleBox& box,
                          std::span<const std::uint8_t> pagePixels, unsigned pageSize,
                          RectF region, Color ink, ContrastCanvas& cc) {
    const auto rx = static_cast<std::size_t>(region.x - cc.canvas.x);
    const auto ry = static_cast<std::size_t>(region.y - cc.canvas.y);
    const float maxTex = float(pageSize - 1);
    const float uSpan = glyph.p2 - glyph.p0;
    const float vSpan = glyph.p3 - glyph.p1;
    double minimum = 21;
    for (int y = box.top; y < box.bottom; ++y) {
        const float ty = (glyph.p1 + ((float(y) + 0.5f - box.gy0) / box.gh) * vSpan) *
                         gfx::SkylineAtlas::maxSize;
        if (!std::isfinite(ty)) continue;
        const auto* atlasRow =
            pagePixels.data() + std::size_t(unsigned(std::clamp(ty, 0.0f, maxTex))) * pageSize;
        const auto* bgRow = cc.bg.data() + ((ry + std::size_t(y)) * cc.cw + rx) * 4;
        for (int x = box.left; x < box.right; ++x) {
            const float tx = (glyph.p0 + ((float(x) + 0.5f - box.gx0) / box.gw) * uSpan) *
                             gfx::SkylineAtlas::maxSize;
            if (!std::isfinite(tx) || atlasRow[unsigned(std::clamp(tx, 0.0f, maxTex))] == 0) continue;
            minimum = std::min(minimum,
                               cc.memo.evaluate(glyph.fill_rgba, ink, packPixel(bgRow + std::size_t(x) * 4)));
        }
    }
    return minimum;
}

double sampleGlyphBilinear(const DrawPrim& glyph, const GlyphSampleBox& box,
                           std::span<const std::uint8_t> pagePixels, unsigned pageSize,
                           RectF region, Color ink, ContrastCanvas& cc) {
    const auto rx = static_cast<std::size_t>(region.x - cc.canvas.x);
    const auto ry = static_cast<std::size_t>(region.y - cc.canvas.y);
    const float uSpan = glyph.p2 - glyph.p0;
    const float vSpan = glyph.p3 - glyph.p1;
    double minimum = 21;
    for (int y = box.top; y < box.bottom; ++y) {
        const float ty = (glyph.p1 + ((float(y) + 0.5f - box.gy0) / box.gh) * vSpan) *
                         gfx::SkylineAtlas::maxSize;
        const auto* bgRow = cc.bg.data() + ((ry + std::size_t(y)) * cc.cw + rx) * 4;
        for (int x = box.left; x < box.right; ++x) {
            const float tx = (glyph.p0 + ((float(x) + 0.5f - box.gx0) / box.gw) * uSpan) *
                             gfx::SkylineAtlas::maxSize;
            if (sampleR8Bilinear(pagePixels, pageSize, tx, ty) == 0) continue;
            minimum = std::min(minimum,
                               cc.memo.evaluate(glyph.fill_rgba, ink, packPixel(bgRow + std::size_t(x) * 4)));
        }
    }
    return minimum;
}

bool hasCoveredPixelDirect(const DrawPrim& glyph, const GlyphSampleBox& box,
                           std::span<const std::uint8_t> pagePixels, unsigned pageSize) {
    const bool bilinear = (glyph.flags & gfx::Bilinear) != 0;
    const float maxTex = float(pageSize - 1);
    const float uSpan = glyph.p2 - glyph.p0;
    const float vSpan = glyph.p3 - glyph.p1;
    for (int y = box.top; y < box.bottom; ++y) {
        const float ty = (glyph.p1 + ((float(y) + 0.5f - box.gy0) / box.gh) * vSpan) *
                         gfx::SkylineAtlas::maxSize;
        if (!std::isfinite(ty)) continue;
        const auto* atlasRow =
            pagePixels.data() + std::size_t(unsigned(std::clamp(ty, 0.0f, maxTex))) * pageSize;
        for (int x = box.left; x < box.right; ++x) {
            const float tx = (glyph.p0 + ((float(x) + 0.5f - box.gx0) / box.gw) * uSpan) *
                             gfx::SkylineAtlas::maxSize;
            if (!std::isfinite(tx)) continue;
            const std::uint8_t a = bilinear ? sampleR8Bilinear(pagePixels, pageSize, tx, ty)
                                            : atlasRow[unsigned(std::clamp(tx, 0.0f, maxTex))];
            if (a != 0) return true;
        }
    }
    return false;
}

bool hasCoveredPixelTile(const DrawList& frame, DrawPrim glyph, const UiContext& context,
                         RectF region, ContrastCanvas& cc) {
    if (!cc.tile.resize(unsigned(region.width), unsigned(region.height),
                        gfx::FramebufferFormat::RGBA8))
        return true;
    cc.tileList.clear();
    glyph.fill_rgba = 0xffffffffu;
    appendTile(cc.tileList, frame, glyph, region);
    cc.tile.render(cc.tileList, context.glyphs.atlas, context.sprites.atlas);
    const auto mp = cc.tile.pixels();
    for (std::size_t i = 3; i < mp.size(); i += 4)
        if (mp[i] != 0) return true;
    return false;
}

bool glyphHasCoveredPixel(const DrawList& frame, const DrawPrim& glyph, const UiContext& context,
                          RectF viewport, ContrastCanvas& cc) {
    const auto region =
        pixelBounds(boxOf(glyph).intersected(frame.clipBounds(glyph.clip_id)).intersected(viewport));
    if (region.empty()) return false;
    const auto& atlas = context.glyphs.atlas;
    if (!canDirectSampleGlyph(frame, glyph, atlas, region))
        return hasCoveredPixelTile(frame, glyph, context, region, cc);
    const auto pagePixels = atlas.pagePixels(glyph.atlas_page);
    const unsigned pageSize = atlas.pageSize(glyph.atlas_page);
    if (pageSize == 0 || pagePixels.size() < std::size_t(pageSize) * pageSize) return false;
    const auto box = computeGlyphSampleBox(frame, glyph, region);
    return !box.empty() && hasCoveredPixelDirect(glyph, box, pagePixels, pageSize);
}

double minimumRatioOnBg(const ContrastCanvas& cc, RectF region, std::uint32_t inkPremul,
                        Color ink, ContrastMemo& memo) {
    const auto rx = static_cast<std::size_t>(region.x - cc.canvas.x);
    const auto ry = static_cast<std::size_t>(region.y - cc.canvas.y);
    const auto mw = cc.tile.width();
    const auto mh = cc.tile.height();
    const auto mp = cc.tile.pixels();
    double minimum = 21;
    for (unsigned y = 0; y < mh; ++y) {
        const std::size_t bgRow = (ry + y) * cc.cw + rx;
        const std::size_t mRow = std::size_t(y) * mw;
        for (unsigned x = 0; x < mw; ++x) {
            if (!mp[(mRow + x) * 4 + 3]) continue;
            const auto* p = cc.bg.data() + (bgRow + x) * 4;
            minimum = std::min(minimum, memo.evaluate(inkPremul, ink, packPixel(p)));
        }
    }
    return minimum;
}

double sampleGlyphOnBg(const DrawList& frame, DrawPrim glyph, const UiContext& context, RectF viewport,
                       ContrastCanvas& cc) {
    const auto region =
        pixelBounds(boxOf(glyph).intersected(frame.clipBounds(glyph.clip_id)).intersected(viewport));
    if (region.empty()) return 21;
    const std::uint32_t inkPremul = glyph.fill_rgba;
    const auto ink = Color::fromPremultipliedRgba8(inkPremul);
    const auto& atlas = context.glyphs.atlas;
    if (canDirectSampleGlyph(frame, glyph, atlas, region)) {
        const auto pagePixels = atlas.pagePixels(glyph.atlas_page);
        const unsigned pageSize = atlas.pageSize(glyph.atlas_page);
        if (pageSize == 0 || pagePixels.size() < std::size_t(pageSize) * pageSize) return 21;
        const auto box = computeGlyphSampleBox(frame, glyph, region);
        if (box.empty()) return 21;
        return (glyph.flags & gfx::Bilinear) != 0
                   ? sampleGlyphBilinear(glyph, box, pagePixels, pageSize, region, ink, cc)
                   : sampleGlyphNearest(glyph, box, pagePixels, pageSize, region, ink, cc);
    }
    if (!cc.tile.resize(unsigned(region.width), unsigned(region.height),
                        gfx::FramebufferFormat::RGBA8))
        return 0;
    // Coverage determines where to sample. WCAG compares the intended ink
    // (including its opacity) rather than the antialiased edge color.
    cc.tileList.clear();
    glyph.fill_rgba = 0xffffffffu;
    appendTile(cc.tileList, frame, glyph, region);
    cc.tile.render(cc.tileList, context.glyphs.atlas, context.sprites.atlas);
    return minimumRatioOnBg(cc, region, inkPremul, ink, cc.memo);
}

bool isTextGlyph(const DrawPrim& prim) noexcept {
    return PrimKind(prim.kind) == PrimKind::GlyphMask && (prim.flags & gfx::PrimFlag::PathMask) == 0;
}

struct TextTarget {
    NodeId nodeId{kInvalidNodeId};
    std::string id;
    RectF physicalBounds{};
    RectF logicalBounds{};
    bool largeOrIcon{};
};

struct TargetIndex {
    std::unordered_map<NodeId, std::size_t> byNode;
    std::vector<std::pair<std::uint32_t, std::size_t>> byHash;
    std::vector<TextTarget> targets;
    std::unordered_set<NodeId> excludedNodes;
    bool filterUnknownFrameNodes{false};

    void add(TextTarget target) {
        const std::size_t idx = targets.size();
        const std::uint32_t hash = ui::semanticHash(target.id);
        if (target.nodeId != kInvalidNodeId) byNode.emplace(target.nodeId, idx);
        byHash.emplace_back(hash, idx);
        targets.push_back(std::move(target));
    }

    void finalize() {
        std::stable_sort(byHash.begin(), byHash.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
    }
};

struct ResolvedTarget {
    NodeId nodeId{kInvalidNodeId};
    std::string_view semanticId;
    RectF logicalBounds{};
    bool largeOrIcon{};
    bool skip{false};
};

struct FailedKeys {
    std::unordered_set<NodeId> nodes;
    std::unordered_set<std::uint32_t> fallback;

    bool contains(NodeId nodeId, std::uint32_t tag) const {
        return nodeId != kInvalidNodeId ? nodes.contains(nodeId) : fallback.contains(tag);
    }

    bool insert(NodeId nodeId, std::uint32_t tag) {
        return nodeId != kInvalidNodeId ? nodes.insert(nodeId).second : fallback.insert(tag).second;
    }
};

RectF toLogical(RectF phys, float scale) noexcept {
    const float inv = (std::isfinite(scale) && scale > 0.f) ? 1.f / scale : 1.f;
    return {phys.x * inv, phys.y * inv, phys.width * inv, phys.height * inv};
}

ResolvedTarget resolveByHash(const DrawPrim& glyph, const TargetIndex& index, float scale) {
    const auto byHash = [](const auto& a, const auto& b) { return a.first < b.first; };
    const std::pair<std::uint32_t, std::size_t> key{glyph.semantic_id, 0};
    auto [first, last] = std::equal_range(index.byHash.begin(), index.byHash.end(), key, byHash);
    const TextTarget* best = nullptr;
    double most = -1.0;
    for (auto it = first; it != last; ++it) {
        const auto& candidate = index.targets[it->second];
        const double overlap = area(candidate.physicalBounds.intersected(boxOf(glyph)));
        if (overlap > most) {
            most = overlap;
            best = &candidate;
        }
    }
    if (!best) return {kInvalidNodeId, {}, toLogical(boxOf(glyph), scale), false, false};
    return {best->nodeId, best->id, best->logicalBounds, best->largeOrIcon, false};
}

ResolvedTarget resolveGlyphTarget(const DrawPrim& glyph, const TargetIndex& index,
                                  const UiContext* context, float scale) {
    if (context) {
        if (const auto* fsid = context->frameSemanticId(glyph.semantic_id)) {
            if (index.excludedNodes.contains(fsid->nodeId)) return {fsid->nodeId, {}, {}, false, true};
            if (auto it = index.byNode.find(fsid->nodeId); it != index.byNode.end()) {
                const auto& t = index.targets[it->second];
                return {t.nodeId, t.id, t.logicalBounds, t.largeOrIcon, false};
            }
            if (index.filterUnknownFrameNodes) return {fsid->nodeId, {}, {}, false, true};
            return {fsid->nodeId, fsid->semanticId, toLogical(boxOf(glyph), scale), false, false};
        }
    }
    return resolveByHash(glyph, index, scale);
}

void collectExcludedNodes(const Widget& w, TargetIndex& targets) {
    targets.excludedNodes.insert(w.nodeId());
    for (const auto& child : w.children()) collectExcludedNodes(*child, targets);
}

struct ScopedHideDevToolsOverlays {
    std::vector<Widget*> hidden;

    ScopedHideDevToolsOverlays(Widget& root, TargetIndex& targets) { hideChildren(root, targets); }
    ~ScopedHideDevToolsOverlays() {
        for (auto* w : hidden) w->visible = true;
    }
    ScopedHideDevToolsOverlays(const ScopedHideDevToolsOverlays&) = delete;
    ScopedHideDevToolsOverlays& operator=(const ScopedHideDevToolsOverlays&) = delete;

private:
    void hideChildren(Widget& parent, TargetIndex& targets) {
        for (auto& child : parent.children()) {
            if (child->isDevToolsOverlay) {
                collectExcludedNodes(*child, targets);
                if (child->visible) {
                    child->visible = false;
                    hidden.push_back(child.get());
                }
                continue;
            }
            hideChildren(*child, targets);
        }
    }
};

float largeTextThreshold(const UiContext* context) noexcept {
    return (context && context->font().names().weight >= 700) ? 14.f * 96.f / 72.f : 24.f;
}

void registerText(const Widget& w, TargetIndex& targets, const UiContext& context) {
    auto* label = dynamic_cast<const Label*>(&w);
    const float large = largeTextThreshold(&context);
    bool relaxed = dynamic_cast<const ToolButton*>(&w) || (label && label->fontSize >= large);
    targets.add({w.nodeId(), w.semanticId, context.physical(w.clippedBounds), w.clippedBounds, relaxed});
    if (auto* list = dynamic_cast<const VirtualList*>(&w)) {
        auto [lo, hi] = list->visibleRange();
        for (size_t i = lo; i < hi; ++i) {
            auto box = list->itemBounds(i);
            auto clipped = box.intersected(w.clippedBounds);
            if (clipped.empty()) continue;
            auto rowId = makeVirtualNodeId(list->virtualOwnerSlot(), static_cast<std::uint32_t>(i));
            targets.add({rowId, list->itemId(i), context.physical(box), clipped, false});
        }
    }
}

void walk(Widget& root, UiContext& context, Widget& w, TargetIndex& targets, AuditReport& report) {
    if (!w.visible) return;
    if (w.isDevToolsOverlay) {
        collectExcludedNodes(w, targets);
        return;
    }
    if (control(w) && w.interactive()) checkControl(root, context, w, report);
    if (w.clippedBounds.empty()) return;
    if (w.textTruncated && !w.allowElide)
        report.violations.push_back({"SilentTruncation", w.semanticId, "Text elided without permission",
                                     0, 0, w.nodeId(), w.clippedBounds});
    registerText(w, targets, context);
    siblings(w, report);
    for (auto& child : w.children()) walk(root, context, *child, targets, report);
}

size_t lastGlyphIndex(const DrawList& frame) {
    auto prims = frame.prims();
    for (size_t i = prims.size(); i-- > 0;)
        if (isTextGlyph(prims[i])) return i + 1;
    return 0;
}

void checkGlyphUniform(const DrawList& frame, const DrawPrim& prim, const UiContext& context,
                       RectF viewport, const TargetIndex& targets, ContrastCanvas& cc,
                       FailedKeys& failed, AuditReport& report) {
    const auto ink = Color::fromPremultipliedRgba8(prim.fill_rgba);
    const double ratio = cc.memo.evaluate(prim.fill_rgba, ink, cc.uniformPixel);
    if (ratio >= 4.5) return;
    const auto target = resolveGlyphTarget(prim, targets, &context, context.scale);
    if (target.skip || failed.contains(target.nodeId, prim.semantic_id)) return;
    const bool icon = !(prim.flags & gfx::StemDarkening);
    const double minimum = target.largeOrIcon || icon ? 3.0 : 4.5;
    if (ratio >= minimum) return;
    if (!glyphHasCoveredPixel(frame, prim, context, viewport, cc)) return;
    if (failed.insert(target.nodeId, prim.semantic_id))
        report.violations.push_back({"DrawListWcagContrast", std::string(target.semanticId),
                                     "Insufficient contrast against rendered background", ratio, minimum,
                                     target.nodeId, target.logicalBounds});
}

void checkGlyphContrast(const DrawList& frame, const DrawPrim& prim, const UiContext& context,
                        RectF viewport, const TargetIndex& targets, ContrastCanvas& cc,
                        FailedKeys& failed, AuditReport& report) {
    if (cc.state != BgState::Materialized) {
        checkGlyphUniform(frame, prim, context, viewport, targets, cc, failed, report);
        return;
    }
    const auto target = resolveGlyphTarget(prim, targets, &context, context.scale);
    if (target.skip || failed.contains(target.nodeId, prim.semantic_id)) return;
    const bool icon = !(prim.flags & gfx::StemDarkening);
    const double minimum = target.largeOrIcon || icon ? 3.0 : 4.5;
    const double ratio = sampleGlyphOnBg(frame, prim, context, viewport, cc);
    if (ratio < minimum && failed.insert(target.nodeId, prim.semantic_id))
        report.violations.push_back({"DrawListWcagContrast", std::string(target.semanticId),
                                     "Insufficient contrast against rendered background", ratio, minimum,
                                     target.nodeId, target.logicalBounds});
}

void recordBackgroundPrim(const DrawList& frame, std::size_t idx, ContrastCanvas& cc) {
    const auto& prim = frame.prims()[idx];
    if (isNoopRect(prim)) return;
    if (isFullCanvasOpaqueRect(frame, prim, cc.canvas)) {
        cc.pending.clear();
        cc.state = BgState::UniformColor;
        cc.uniformPixel = prim.fill_rgba;
        return;
    }
    if (!primRegion(frame, prim, cc.canvas).empty()) cc.pending.push_back(idx);
}

void checkPixelGlyphContrast(const DrawList& frame, const DrawPrim& prim,
                             std::span<const std::uint8_t> rgbaPixels, unsigned width, unsigned height,
                             RectF viewport, float scale, const TargetIndex& targets,
                             ContrastMemo& memo, FailedKeys& failed, AuditReport& report,
                             const UiContext* context = nullptr);

void seedDefaultBg(ContrastCanvas& cc, const UiContext& context) noexcept {
    if (cc.state != BgState::Transparent || context.theme.window.a == 0) return;
    cc.uniformPixel = UiContext::rgba(context.theme.window).premultiply().pack();
    cc.state = BgState::UniformColor;
}

bool hasMatchingPixels(std::span<const std::uint8_t> rgbaPixels, unsigned pxWidth,
                       unsigned pxHeight, const ContrastCanvas& cc) noexcept {
    if (pxWidth != cc.cw || pxHeight != cc.ch) return false;
    const std::size_t bytes = std::size_t(cc.cw) * cc.ch * 4;
    return bytes > 0 && rgbaPixels.size() >= bytes;
}

void evaluateContrastGlyph(const DrawList& frame, const DrawPrim& prim, const UiContext& context,
                           RectF viewport, const TargetIndex& targets, ContrastCanvas& cc,
                           std::span<const std::uint8_t> rgbaPixels, unsigned pxWidth,
                           unsigned pxHeight, FailedKeys& failed, AuditReport& report) {
    if (cc.state == BgState::Transparent && cc.pending.empty() && !rgbaPixels.empty()) {
        seedDefaultBg(cc, context);
        if (cc.state == BgState::Transparent &&
            hasMatchingPixels(rgbaPixels, pxWidth, pxHeight, cc)) {
            checkPixelGlyphContrast(frame, prim, rgbaPixels, pxWidth, pxHeight, viewport,
                                    context.scale, targets, cc.memo, failed, report, &context);
            return;
        }
    }
    flushPending(frame, context, cc);
    checkGlyphContrast(frame, prim, context, viewport, targets, cc, failed, report);
}

void checkContrast(const DrawList& frame, const UiContext& context, RectF viewport,
                   const TargetIndex& targets, AuditReport& report,
                   std::span<const std::uint8_t> rgbaPixels = {},
                   unsigned pxWidth = 0, unsigned pxHeight = 0) {
    const size_t limit = lastGlyphIndex(frame);
    auto canvas = pixelBounds(viewport);
    if (limit == 0 || canvas.empty()) return;
    constexpr unsigned maxPixels = 64 * 1024 * 1024;
    const auto cw = static_cast<unsigned>(canvas.width), ch = static_cast<unsigned>(canvas.height);
    if (cw > maxPixels / ch) return;
    ContrastCanvas cc{canvas, cw, ch};
    FailedKeys failed;
    const auto prims = frame.prims();
    for (size_t i = 0; i < limit; ++i) {
        if (!isTextGlyph(prims[i])) {
            recordBackgroundPrim(frame, i, cc);
        } else {
            evaluateContrastGlyph(frame, prims[i], context, viewport, targets, cc, rgbaPixels,
                                  pxWidth, pxHeight, failed, report);
        }
    }
}

void checkMissingGlyphs(const Widget& root, const UiContext& context, AuditReport& report) {
    if (context.glyphs.missingGlyphs > 0)
        report.violations.push_back({"MissingGlyphTofu", root.semanticId,
                                     "Rendered frame contains missing glyphs",
                                     double(context.glyphs.missingGlyphs), 0,
                                     root.nodeId(), root.bounds});
}

void collectFocusable(Widget& w, std::vector<Widget*>& out) {
    if (!w.visible || w.isDevToolsOverlay || !w.states.enabled) return;
    if (w.states.focusable && w.interactive()) out.push_back(&w);
    for (auto& child : w.children()) collectFocusable(*child, out);
}

void checkFocusTraversal(Widget& root, UiContext& context, AuditReport& report) {
    auto* scope = root.focusScope();
    std::vector<Widget*> expected;
    collectFocusable(*scope, expected);
    if (expected.empty()) return;
    auto* original = context.focused();
    WeakRef<Widget> saved = original ? WeakRef<Widget>(*original) : WeakRef<Widget>{};
    std::set<Widget*> visited;
    for (size_t step = 0; step < expected.size() + 1; ++step) {
        context.traverse(*scope, false);
        auto* current = context.focused();
        if (!current) continue;
        if (!current->within(*scope)) {
            report.violations.push_back({"FocusTraversal", current->semanticId,
                                         "Focus escaped active focus scope", 0, 0,
                                         current->nodeId(), current->bounds});
            break;
        }
        visited.insert(current);
    }
    context.focus(resolveWeak(saved));
    for (auto* target : expected)
        if (!visited.contains(target))
            report.violations.push_back({"FocusTraversal", target->semanticId,
                                         "Focusable control unreachable via Tab traversal", 0, 0,
                                         target->nodeId(), target->bounds});
}

// --- Passive read-only audit helpers ---

using SnapshotMap = std::unordered_map<NodeId, const A11yNode*>;

SnapshotMap buildSnapshotMap(const SemanticSnapshot& snapshot) {
    SnapshotMap map;
    map.reserve(snapshot.nodes.size());
    for (const auto& node : snapshot.nodes) map.emplace(node.id, &node);
    return map;
}

float inferScale(const SemanticSnapshot& snapshot, unsigned width, const UiContext* context) noexcept {
    if (context && std::isfinite(context->scale) && context->scale > 0.f) return context->scale;
    if (const auto* root = snapshot.find(snapshot.rootId); root && root->bounds.width > 0.f && width > 0) {
        const float ratio = float(width) / root->bounds.width;
        if (std::isfinite(ratio) && ratio > 0.f) return ratio;
    }
    return 1.0f;
}

bool scrollableRole(SemanticRole role) noexcept {
    return role == SemanticRole::ScrollArea || role == SemanticRole::List ||
           role == SemanticRole::Table || role == SemanticRole::Tree;
}

bool overlayRole(SemanticRole role) noexcept {
    return role == SemanticRole::Dialog || role == SemanticRole::Menu || role == SemanticRole::Alert;
}

bool hasScrollableAncestor(const A11yNode& node, const SnapshotMap& byId) noexcept {
    for (auto pid = node.parentId; pid != kInvalidNodeId;) {
        auto it = byId.find(pid);
        if (it == byId.end()) return false;
        if (scrollableRole(it->second->role)) return true;
        pid = it->second->parentId;
    }
    return false;
}

bool hasOverlayChild(const A11yNode& parent, const SnapshotMap& byId) noexcept {
    for (NodeId cid : parent.children) {
        auto it = byId.find(cid);
        if (it != byId.end() && overlayRole(it->second->role)) return true;
    }
    return false;
}

bool passiveControl(const A11yNode& node) noexcept {
    return node.states.focusable || interactiveRole(node.role);
}

void checkPassiveSiblings(const A11yNode& parent, const SnapshotMap& byId, AuditReport& report) {
    if (parent.children.size() < 2 || hasOverlayChild(parent, byId)) return;
    std::vector<const A11yNode*> seen;
    seen.reserve(parent.children.size());
    for (NodeId cid : parent.children) {
        auto it = byId.find(cid);
        if (it == byId.end() || it->second->clippedBounds.empty()) continue;
        const auto* child = it->second;
        for (const auto* other : seen) {
            const double overlap = area(child->clippedBounds.intersected(other->clippedBounds));
            if (overlap > 0.0)
                report.violations.push_back({"SiblingOverlap", child->semanticId,
                                             "Overlaps " + other->semanticId, overlap, 0.0,
                                             child->id, child->clippedBounds});
        }
        seen.push_back(child);
    }
}

void checkPassiveMinTargetSize(const A11yNode& node, AuditReport& report) {
    if (isVirtualNodeId(node.id) || excludedTargetRole(node.role)) return;
    if (node.bounds.width >= 24.f && node.bounds.height >= 24.f) return;
    const double actual = std::min(double(node.bounds.width), double(node.bounds.height));
    report.violations.push_back({"MinTargetSize", node.semanticId,
                                 "Interactive target below 24x24 logical pixels", actual, 24.0,
                                 node.id, node.bounds});
}

void checkPassiveNodeGeometry(const A11yNode& node, const SnapshotMap& byId, AuditReport& report) {
    if (!node.states.enabled || !passiveControl(node)) return;
    checkPassiveMinTargetSize(node, report);
    if (hasScrollableAncestor(node, byId) || area(node.bounds) <= 0.0) return;
    const double fraction = area(node.clippedBounds) / area(node.bounds);
    if (fraction < 0.95)
        report.violations.push_back({"UnintendedClipping", node.semanticId,
                                     "Visible fraction below minimum", fraction, 0.95,
                                     node.id, node.clippedBounds});
}

void populatePassiveTargets(const SemanticSnapshot& snapshot, float scale, TargetIndex& targets) {
    for (const auto& node : snapshot.nodes) {
        RectF phys{node.clippedBounds.x * scale, node.clippedBounds.y * scale,
                   node.clippedBounds.width * scale, node.clippedBounds.height * scale};
        targets.add({node.id, node.semanticId, phys, node.clippedBounds, false});
    }
    targets.filterUnknownFrameNodes = !snapshot.nodes.empty();
    targets.finalize();
}

void markTargetLargeIfLabel(NodeId nodeId, const SnapshotMap& byId, TargetIndex& targets) {
    if (nodeId == kInvalidNodeId) return;
    auto nit = byId.find(nodeId);
    if (nit == byId.end() || nit->second->role != SemanticRole::Label) return;
    if (auto tit = targets.byNode.find(nodeId); tit != targets.byNode.end())
        targets.targets[tit->second].largeOrIcon = true;
}

void markLargeTextTargets(const DrawList& frame, const SnapshotMap& byId, float scale,
                          const UiContext* context, TargetIndex& targets) {
    const float inv = scale > 0.f ? 1.f / scale : 1.f;
    const float large = largeTextThreshold(context);
    for (const auto& prim : frame.prims()) {
        if (!isTextGlyph(prim) || (prim.y1 - prim.y0) * inv < large) continue;
        const auto resolved = resolveGlyphTarget(prim, targets, context, scale);
        if (!resolved.skip) markTargetLargeIfLabel(resolved.nodeId, byId, targets);
    }
}

bool glyphOverflowsClip(const DrawPrim& prim, const DrawList& frame) noexcept {
    if (!isTextGlyph(prim) || prim.clip_id == 0) return false;
    const auto box = boxOf(prim);
    const auto clip = frame.clipBounds(prim.clip_id);
    if (box.empty()) return false;
    return box.right() > clip.right() + 1.f || box.bottom() > clip.bottom() + 1.f;
}

bool isNonScrollableLabel(NodeId nodeId, const SnapshotMap& byId) noexcept {
    auto it = byId.find(nodeId);
    return it != byId.end() && it->second->role == SemanticRole::Label &&
           !hasScrollableAncestor(*it->second, byId);
}

void checkPassiveTextOverflow(const DrawList& frame, const TargetIndex& targets,
                              const SnapshotMap& byId, float scale, const UiContext* context,
                              AuditReport& report) {
    FailedKeys reported;
    for (const auto& prim : frame.prims()) {
        if (!glyphOverflowsClip(prim, frame)) continue;
        const auto target = resolveGlyphTarget(prim, targets, context, scale);
        if (target.skip || reported.contains(target.nodeId, prim.semantic_id)) continue;
        if (!isNonScrollableLabel(target.nodeId, byId)) continue;
        if (reported.insert(target.nodeId, prim.semantic_id))
            report.violations.push_back({"SilentTruncation", std::string(target.semanticId),
                                         "Text glyphs overflow clip bounds", 0, 0,
                                         target.nodeId, target.logicalBounds});
    }
}

struct RingContrast {
    double minNonInk{21.0};
    double minAll{21.0};
    bool hasNonInk{false};
    bool hasAny{false};

    void sample(std::uint32_t bgPremul, std::uint32_t inkPremul, Color ink, ContrastMemo& memo) {
        const double r = memo.evaluate(inkPremul, ink, bgPremul);
        minAll = std::min(minAll, r);
        hasAny = true;
        if (bgPremul != inkPremul) {
            minNonInk = std::min(minNonInk, r);
            hasNonInk = true;
        }
    }

    double result() const noexcept { return hasNonInk ? minNonInk : minAll; }
};

void sampleRowRing(std::span<const std::uint8_t> rgba, unsigned width, int y, int x0, int x1,
                   std::uint32_t inkPremul, Color ink, ContrastMemo& memo, RingContrast& out) {
    const auto* row = rgba.data() + std::size_t(y) * width * 4;
    for (int x = x0; x < x1; ++x)
        out.sample(packPixel(row + std::size_t(x) * 4), inkPremul, ink, memo);
}

void sampleColRing(std::span<const std::uint8_t> rgba, unsigned width, int x, int y0, int y1,
                   std::uint32_t inkPremul, Color ink, ContrastMemo& memo, RingContrast& out) {
    for (int y = y0; y < y1; ++y)
        out.sample(packPixel(rgba.data() + (std::size_t(y) * width + std::size_t(x)) * 4),
                   inkPremul, ink, memo);
}

void sampleFallbackRing(std::span<const std::uint8_t> rgba, unsigned width, PixelBox box,
                        std::uint32_t inkPremul, Color ink, ContrastMemo& memo, RingContrast& ring) {
    if (box.x0 > 0) sampleColRing(rgba, width, box.x0 - 1, box.y0, box.y1, inkPremul, ink, memo, ring);
    if (box.x1 < int(width)) sampleColRing(rgba, width, box.x1, box.y0, box.y1, inkPremul, ink, memo, ring);
}

double sampleGlyphFromPixels(std::span<const std::uint8_t> rgba, unsigned width, unsigned height,
                             RectF region, const DrawPrim& prim, ContrastMemo& memo) {
    const PixelBox box{std::clamp(int(region.x), 0, int(width)),
                       std::clamp(int(region.y), 0, int(height)),
                       std::clamp(int(region.right()), 0, int(width)),
                       std::clamp(int(region.bottom()), 0, int(height))};
    if (box.empty()) return 21.0;
    const Color ink = Color::fromPremultipliedRgba8(prim.fill_rgba);
    RingContrast ring;
    if (box.y0 > 0) sampleRowRing(rgba, width, box.y0 - 1, box.x0, box.x1, prim.fill_rgba, ink, memo, ring);
    if (box.y1 < int(height)) sampleRowRing(rgba, width, box.y1, box.x0, box.x1, prim.fill_rgba, ink, memo, ring);
    if (!ring.hasAny) sampleFallbackRing(rgba, width, box, prim.fill_rgba, ink, memo, ring);
    return ring.hasAny ? ring.result() : 21.0;
}

void checkPixelGlyphContrast(const DrawList& frame, const DrawPrim& prim,
                             std::span<const std::uint8_t> rgbaPixels, unsigned width, unsigned height,
                             RectF viewport, float scale, const TargetIndex& targets,
                             ContrastMemo& memo, FailedKeys& failed, AuditReport& report,
                             const UiContext* context) {
    const auto region =
        pixelBounds(boxOf(prim).intersected(frame.clipBounds(prim.clip_id)).intersected(viewport));
    if (region.empty()) return;
    const auto target = resolveGlyphTarget(prim, targets, context, scale);
    if (target.skip || failed.contains(target.nodeId, prim.semantic_id)) return;
    const bool icon = !(prim.flags & gfx::StemDarkening);
    const double minimum = target.largeOrIcon || icon ? 3.0 : 4.5;
    const double ratio = sampleGlyphFromPixels(rgbaPixels, width, height, region, prim, memo);
    if (ratio < minimum && failed.insert(target.nodeId, prim.semantic_id))
        report.violations.push_back({"DrawListWcagContrast", std::string(target.semanticId),
                                     "Insufficient contrast against rendered background", ratio, minimum,
                                     target.nodeId, target.logicalBounds});
}

void checkContrastFromPixels(const DrawList& frame, std::span<const std::uint8_t> rgbaPixels,
                             unsigned width, unsigned height, float scale,
                             const TargetIndex& targets, AuditReport& report) {
    const std::size_t need = std::size_t(width) * height * 4;
    if (width == 0 || height == 0 || rgbaPixels.size() < need) return;
    const RectF viewport{0.f, 0.f, float(width), float(height)};
    ContrastMemo memo;
    FailedKeys failed;
    for (const auto& prim : frame.prims()) {
        if (isTextGlyph(prim))
            checkPixelGlyphContrast(frame, prim, rgbaPixels, width, height, viewport, scale,
                                    targets, memo, failed, report);
    }
}
bool finiteBounds(RectF b) noexcept {
    return !b.empty() && std::isfinite(b.x) && std::isfinite(b.y) &&
           std::isfinite(b.width) && std::isfinite(b.height);
}
} // namespace

AuditReport auditPassive(const gfx::DrawList& frame,
                         const ui::SemanticSnapshot& snapshot,
                         std::span<const std::uint8_t> rgbaPixels,
                         unsigned width,
                         unsigned height,
                         const ui::UiContext* context) {
    AuditReport report;
    const auto byId = buildSnapshotMap(snapshot);
    const float scale = inferScale(snapshot, width, context);
    for (const auto& node : snapshot.nodes) {
        checkPassiveNodeGeometry(node, byId, report);
        checkPassiveSiblings(node, byId, report);
    }
    TargetIndex targets;
    populatePassiveTargets(snapshot, scale, targets);
    markLargeTextTargets(frame, byId, scale, context, targets);
    checkPassiveTextOverflow(frame, targets, byId, scale, context, report);
    const RectF viewport{0.f, 0.f, float(width), float(height)};
    if (context) {
        checkContrast(frame, *context, viewport, targets, report, rgbaPixels, width, height);
    } else {
        checkContrastFromPixels(frame, rgbaPixels, width, height, scale, targets, report);
    }
    report.passed = report.violations.empty();
    return report;
}

AuditReport runAudits(ui::Widget& root, ui::UiContext& context, const gfx::DrawList& frame) {
    AuditReport report;
    TargetIndex targets;
    {
        ScopedHideDevToolsOverlays hideOverlays(root, targets);
        walk(root, context, root, targets, report);
        targets.finalize();
        checkMissingGlyphs(root, context, report);
        checkFocusTraversal(root, context, report);
    }
    checkContrast(frame, context, context.physical(root.bounds), targets, report);
    report.passed = report.violations.empty();
    return report;
}

core::JsonValue AuditReport::toJson() const {
    using Json = core::JsonValue;
    Json::Array issues;
    for (const auto& issue : violations) {
        Json::Object obj{{"audit", issue.audit}, {"semanticId", issue.semanticId},
                         {"message", issue.message}, {"actual", issue.actual},
                         {"required", issue.required}};
        if (issue.nodeId != ui::kInvalidNodeId) obj["nodeId"] = std::to_string(issue.nodeId);
        if (finiteBounds(issue.bounds)) {
            obj["bounds"] = Json::Object{{"x", double(issue.bounds.x)},
                                         {"y", double(issue.bounds.y)},
                                         {"width", double(issue.bounds.width)},
                                         {"height", double(issue.bounds.height)}};
        }
        issues.emplace_back(std::move(obj));
    }
    return Json::Object{{"passed", passed}, {"violations", std::move(issues)}};
}
} // namespace nuski::agent
