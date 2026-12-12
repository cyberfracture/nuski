#include <nuski/ui/ui_context.h>
#include <bit>

namespace nuski::ui {
namespace {
WeakRef<Widget> weak(Widget* w) {
    return w ? WeakRef<Widget>(*w) : WeakRef<Widget>{};
}

Widget* observe(WeakRef<Widget> ref) {
    Widget* result{};
    ref.invoke([&](Widget& w) { result = &w; });
    return result;
}

void tabStops(Widget& w, std::vector<Widget*>& stops) {
    if (!w.visible || !w.states.enabled) return;
    if (w.states.focusable) stops.push_back(&w);
    for (auto& child : w.children())
        tabStops(*child, stops);
}

std::uint64_t layoutHash(const Widget& w, std::uint64_t hash) {
    if (!w.visible) return hash;
    auto mix = [&](std::uint32_t v) { hash = (hash ^ v) * 1099511628211ull; };
    mix(semanticHash(w.semanticId));
    mix(static_cast<unsigned>(w.role));
    for (float v : {w.bounds.x, w.bounds.y, w.bounds.width, w.bounds.height})
        mix(std::bit_cast<std::uint32_t>(v));
    for (auto& child : w.children())
        hash = layoutHash(*child, hash);
    mix(0xffffffffu);
    return hash;
}

template <class Handler> Widget* bubble(Widget* w, Handler send) {
    while (w) {
        auto parent = weak(w->parent());
        auto current = weak(w);
        if (w->interactive() && send(*w)) return observe(current);
        w = observe(parent);
    }
    return nullptr;
}

template <class Image> bool validPixels(const Image& image, unsigned channels) {
    return image.width <= gfx::SkylineAtlas::maxSize && image.height <= gfx::SkylineAtlas::maxSize &&
           image.pixels.size() == image.width * image.height * channels;
}
} // namespace

std::optional<GlyphAtlasCache::Glyph> GlyphAtlasCache::lookup(std::uint16_t id, float px, unsigned phase) {
    auto key = std::tuple{id, px, phase};
    auto it = entries_.find(key);
    if (it != entries_.end() && atlas.valid(it->second.region)) return it->second;
    auto bitmap = font.rasterize(id, px, phase);
    auto region = atlas.allocate(bitmap.width, bitmap.height);
    if (!region || !atlas.write(*region, bitmap.alpha)) return {};
    return entries_[key] = Glyph{*region, bitmap.bearing_x, bitmap.bearing_y};
}

void GlyphAtlasCache::draw(Painter& p, const gfx::ShapedRun& run, float x, float baseline, float px,
                           Color color) {
    double pen = x;
    for (auto& g : run.glyphs) {
        double pos = std::round((pen + g.offset_x / 64.0) * 4) / 4;
        pen += g.advance_26_6 / 64.0;
        if (!std::isfinite(pos)) continue;
        auto phase = static_cast<unsigned>((pos - std::floor(pos)) * 4);
        auto glyph = lookup(g.glyph_id, px, phase);
        if (!glyph) continue;
        auto r = glyph->region.rect;
        RectF b{float(std::floor(pos)) + glyph->left, std::round(baseline - g.offset_y / 64.f) - glyph->top,
                float(r.width), float(r.height)};
        p.drawGlyph(b, glyph->region, UiContext::rgba(color), gfx::StemDarkening);
    }
}

std::optional<gfx::AtlasRegion> GlyphAtlasCache::mask(std::string key, const gfx::MaskImage& image) {
    auto it = masks_.find(key);
    if (it != masks_.end() && atlas.valid(it->second)) return it->second;
    if (!validPixels(image, 1)) return {};
    auto region = atlas.allocate(image.width, image.height);
    if (!region || !atlas.write(*region, image.pixels)) return {};
    return masks_[std::move(key)] = *region;
}

std::optional<gfx::AtlasRegion> SpriteAtlasCache::get(std::string key, const gfx::Image& image) {
    auto it = entries_.find(key);
    if (it != entries_.end() && atlas.valid(it->second)) return it->second;
    if (!validPixels(image, 4)) return {};
    auto data = image.pixels;
    for (size_t i = 0; i < data.size(); i += 4)
        for (size_t k = i; k < i + 3; ++k)
            data[k] = gfx::Rgba8::multiply(data[k], data[i + 3]);
    auto region = atlas.allocate(image.width, image.height);
    if (!region || !atlas.write(*region, data)) return {};
    return entries_[std::move(key)] = *region;
}

UiContext::UiContext(gfx::FontFace face, ThemeTokens tokens, EventLoop* loop)
    : theme(tokens), glyphs(std::move(face)), loop(loop) {
}

UiContext::~UiContext() {
    detachLifetime();
    focus_.invoke([](Widget& w) { w.states.focused = false; });
    hover(nullptr);
    cancelCapture();
    flushDeferred();
}

RectF UiContext::physical(RectF b) const {
    return {b.x * scale, b.y * scale, b.width * scale, b.height * scale};
}

void UiContext::fill(Painter& p, RectF b, Color color, float radius) const {
    p.fillRoundedRect(physical(b), gfx::CornerRadii::uniform(radius * scale), rgba(color));
}

void UiContext::outline(Painter& p, RectF b, Color color, float radius, float width) const {
    p.strokeRoundedRect(physical(b), gfx::CornerRadii::uniform(radius * scale), width * scale, rgba(color));
}

float UiContext::width(std::string_view s, float size) const {
    return float(gfx::TextLayout::measure(s, font(), size, scale).width / scale);
}

bool UiContext::text(Painter& p, RectF box, std::string_view s, Color color, float size, bool centered,
                     bool ellipsis) {
    auto b = physical(box);
    if (b.empty()) return !s.empty();
    auto run = gfx::TextLayout::shape(s, font(), size, scale);
    bool clipped = run.width() > b.width;
    if (clipped && ellipsis) {
        auto shortText = gfx::TextLayout::ellipsize(s, font(), size, b.width, scale);
        run = gfx::TextLayout::shape(shortText, font(), size, scale);
    }
    auto m = font().metrics();
    float baseline = b.y + (b.height + (m.ascent + m.descent) * size * scale / m.units_per_em) * 0.5f;
    float x = centered ? b.x + (b.width - float(run.width())) * 0.5f : b.x;
    p.pushClip(b);
    glyphs.draw(p, run, x, baseline, size * scale, color);
    p.popClip();
    return clipped;
}

void UiContext::RenderFrame(Widget& root, gfx::DrawList& list, float w, float h, float factor) {
    flushDeferred();
    scale = std::isfinite(factor) && factor > 0 ? factor : 1;
    root.bind(WeakRef<UiContext>(*this));
    root.measure(w, h);
    root.arrange({0, 0, w, h});
    auto hash = layoutHash(root, std::bit_cast<std::uint32_t>(scale));
    if (hash != previousLayout_) ++layoutRevision;
    previousLayout_ = hash;
    auto* active = focused();
    if (active && (!active->interactive() || !active->within(*root.focusScope()))) focus(nullptr);
    list.clear();
    Painter p(list);
    fill(p, root.bounds, theme.window);
    root.paintTree(p, *this);
    paintTooltip(p, w, h);
}

void UiContext::paintTooltip(Painter& p, float w, float h) {
    auto* tip = hovered();
    if (!tip || tip->tooltip.empty() || !tip->interactive()) return;
    float tw = std::min(w, width(tip->tooltip) + 16);
    RectF b{std::clamp(tip->bounds.x, 0.f, w - tw), std::max(0.f, std::min(h - 28, tip->bounds.bottom() + 4)),
            tw, 28};
    p.setSemanticId(semanticHash(tip->semanticId));
    fill(p, b, theme.tooltip, 5);
    text(p, inset(b, 8, 0), tip->tooltip, theme.onTooltip);
}

void UiContext::destroyLater(Widget& w) {
    if (!w.parent()) return;
    w.visible = false;
    deferred_.emplace_back(w);
    if (focused() && focused()->within(w)) focus(nullptr);
    if (captured() && captured()->within(w)) cancelCapture();
    if (hovered() && hovered()->within(w)) hover(nullptr);
}

void UiContext::flushDeferred() {
    auto pending = std::exchange(deferred_, {});
    for (auto ref : pending)
        ref.invoke([](Widget& w) {
            if (auto parent = w.parent()) parent->take(w);
        });
}

Widget* UiContext::focused() const {
    return observe(focus_);
}
Widget* UiContext::hovered() const {
    return observe(hover_);
}
Widget* UiContext::captured() const {
    return observe(capture_);
}

void UiContext::focus(Widget* target) {
    if (target == focused()) return;
    if (target && (!target->states.focusable || !target->interactive())) return;
    auto previous = std::exchange(focus_, weak(target));
    previous.invoke([](Widget& w) {
        w.states.focused = false;
        w.onFocus(false);
    });
    focus_.invoke([](Widget& w) {
        w.states.focused = true;
        w.onFocus(true);
    });
}

void UiContext::hover(Widget* target) {
    hover_.invoke([](Widget& w) { w.hovered = false; });
    hover_ = weak(target);
    if (target) target->hovered = true;
}

void UiContext::cancelCapture() {
    auto old = std::exchange(capture_, {});
    old.invoke([](Widget& w) { w.onCancel(); });
}

bool UiContext::traverse(Widget& scope, bool backwards) {
    std::vector<Widget*> stops;
    tabStops(*scope.focusScope(), stops);
    if (stops.empty()) return false;
    auto it = std::find(stops.begin(), stops.end(), focused());
    size_t i = it - stops.begin();
    if (backwards)
        i = i ? i - 1 : stops.size() - 1;
    else
        i = it == stops.end() ? 0 : (i + 1) % stops.size();
    focus(stops[i]);
    return true;
}

void UiContext::shortcut(Key key, std::uint8_t mods, std::function<void()> action) {
    shortcuts_[{key, mods}] = std::move(action);
}

void UiContext::copy(std::string s) {
    clipboard_ = std::move(s);
    if (window) window->setClipboardText(clipboard_);
}

std::string UiContext::paste() const {
    return window ? window->clipboardText() : clipboard_;
}

bool UiContext::dispatch(Widget& root, const window::InputEvent& event) {
    bool used = std::visit([&](const auto& e) { return handle(root, e); }, event);
    if (used && window) window->requestFrame();
    return used;
}

bool UiContext::handle(Widget& root, const PointerButtonEvent& e) {
    auto* hit = root.hitTest(e.x, e.y);
    hover(hit);
    if (e.pressed) {
        cancelCapture();
        auto* next = hit;
        while (next && !next->states.focusable)
            next = next->parent();
        focus(next);
    } else if (captured()) {
        hit = captured();
        capture_ = {};
    }
    auto* used = bubble(hit, [&](Widget& w) { return w.onPointer(e, *this); });
    if (e.pressed && used && used->interactive() && used->within(*root.focusScope())) capture_ = weak(used);
    return used;
}

bool UiContext::handle(Widget& root, const PointerMoveEvent& e) {
    auto* hit = root.hitTest(e.x, e.y);
    bool changed = hit != hovered();
    hover(hit);
    auto* target = captured() ? captured() : hit;
    return bubble(target, [&](Widget& w) { return w.onMove(e, *this); }) || changed;
}

bool UiContext::handle(Widget& root, const ScrollEvent& e) {
    return bubble(root.hitTest(e.x, e.y), [&](Widget& w) { return w.onScroll(e, *this); });
}

bool UiContext::handle(Widget& root, const KeyEvent& e) {
    if (!e.pressed) return false;
    auto* scope = root.focusScope();
    if (e.key == Key::Tab) return traverse(*scope, e.mods & window::ModShift);
    auto* target = focused();
    if (!target || !target->within(*scope)) target = scope;
    if (bubble(target, [&](Widget& w) { return w.onKey(e, *this); })) return true;
    auto it = shortcuts_.find({e.key, e.mods});
    if (scope != &root || it == shortcuts_.end() || !it->second) return false;
    auto action = it->second;
    action();
    return true;
}

bool UiContext::handle(Widget& root, const window::TextInputEvent& e) {
    auto* w = focused();
    return w && w->within(*root.focusScope()) && w->interactive() && w->onText(e, *this);
}

bool UiContext::handle(Widget& root, const window::ImePreeditEvent& e) {
    auto* w = focused();
    return w && w->within(*root.focusScope()) && w->interactive() && w->onPreedit(e, *this);
}

bool UiContext::handle(Widget&, const window::FocusEvent& e) {
    if (e.focused) return false;
    cancelCapture();
    hover(nullptr);
    focus(nullptr);
    return true;
}
} // namespace nuski::ui
