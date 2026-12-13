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
std::string_view fallbackGlyphText(char32_t cp, const gfx::FontFace& font) {
    if (cp == 0x25CF) return font.glyphId(0x2022) ? "\xe2\x80\xa2" : "*";
    constexpr std::pair<char32_t, std::string_view> table[]{
        {0x2026, "..."}, {0x2013, "-"},  {0x2014, "-"},  {0x2190, "<-"}, {0x2192, "->"},
        {0x2191, "^"},   {0x2193, "v"},  {0x2022, "-"},  {0x00B7, "-"},  {0x2713, "*"},
        {0x2714, "*"},
    };
    for (auto [code, repl] : table)
        if (code == cp) return repl;
    return {};
}

std::optional<std::string> sanitizeForFont(std::string_view s, const gfx::FontFace& font) {
    std::optional<std::string> out;
    size_t pos = 0;
    while (pos < s.size()) {
        auto sc = gfx::decodeUtf8(s, pos);
        if (sc.codepoint > 127 && font.glyphId(sc.codepoint) == 0) {
            if (auto repl = fallbackGlyphText(sc.codepoint, font); !repl.empty()) {
                if (!out) out.emplace(s.substr(0, pos));
                out->append(repl);
                pos = sc.next_byte;
                continue;
            }
        }
        if (out) out->append(s.substr(pos, sc.next_byte - pos));
        pos = sc.next_byte;
    }
    return out;
}
} // namespace

void IconMask::set(std::string key, gfx::MaskImage image) {
    key_ = std::move(key);
    image_ = std::move(image);
    provider_ = {};
}

void IconMask::setProvider(std::string baseKey, Provider provider) {
    key_ = std::move(baseKey);
    provider_ = std::move(provider);
    image_.reset();
    cachedPx_ = 0;
}

bool IconMask::draw(Painter& p, UiContext& c, RectF box, Color color) {
    const auto phys = c.physical(box);
    const unsigned px = std::max(8L, std::lround(std::min(phys.width, phys.height)));
    if (provider_ && cachedPx_ != px) {
        image_ = provider_(px);
        cachedPx_ = px;
    }
    if (!image_) return false;
    auto region = c.glyphs.mask(provider_ ? key_ + "@" + std::to_string(px) : key_, *image_);
    if (!region) return false;
    float x = std::round(phys.x + (phys.width - image_->width) * 0.5f);
    float y = std::round(phys.y + (phys.height - image_->height) * 0.5f);
    p.drawGlyph({x, y, float(image_->width), float(image_->height)}, *region, c.rgba(color), 0u);
    return true;
}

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
        if (g.glyph_id == 0) {
            ++missingGlyphs;
            continue;
        }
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

std::optional<gfx::AtlasRegion> SpriteAtlasCache::find(const std::string& key) const {
    auto it = entries_.find(key);
    if (it != entries_.end() && atlas.valid(it->second)) return it->second;
    return {};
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
    window = nullptr;
    cancelTooltip();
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

const gfx::ShapedRun& UiContext::shapeCached(std::string_view s, float size) const {
    if (shapeCacheScale_ != scale || shapeCache_.size() > 2048) {
        shapeCache_.clear();
        shapeCacheScale_ = scale;
    }
    if (auto it = shapeCache_.find(std::pair{s, size}); it != shapeCache_.end()) return it->second;
    auto clean = sanitizeForFont(s, font());
    auto run = gfx::TextLayout::shape(clean ? std::string_view(*clean) : s, font(), size, scale);
    return shapeCache_.emplace(ShapeKey{std::string(s), size}, std::move(run)).first->second;
}

float UiContext::width(std::string_view s, float size) const {
    return float(shapeCached(s, size).width() / scale);
}

bool UiContext::text(Painter& p, RectF box, std::string_view s, Color color, float size, bool centered,
                     bool ellipsis) {
    auto b = physical(box);
    if (b.empty()) return !s.empty();
    const auto* run = &shapeCached(s, size);
    bool clipped = run->width() > double(b.width) + 0.5;
    if (clipped && ellipsis) {
        auto shortText = gfx::TextLayout::ellipsize(s, font(), size, b.width, scale);
        run = &shapeCached(shortText, size);
    }
    auto m = font().metrics();
    float baseline = b.y + (b.height + (m.ascent + m.descent) * size * scale / m.units_per_em) * 0.5f;
    float x = centered ? b.x + (b.width - float(run->width())) * 0.5f : b.x;
    p.pushClip(b);
    glyphs.draw(p, *run, x, baseline, size * scale, color);
    p.popClip();
    return clipped;
}

void UiContext::RenderFrame(Widget& root, gfx::DrawList& list, float w, float h, float factor) {
    flushDeferred();
    scale = std::isfinite(factor) && factor > 0 ? factor : 1;
    ++layoutEpoch_;
    root.bind(WeakRef<UiContext>(*this));
    root.measureCached(w, h);
    root.arrange({0, 0, w, h});
    auto hash = layoutHash(root, std::bit_cast<std::uint32_t>(scale));
    if (hash != previousLayout_) ++layoutRevision;
    previousLayout_ = hash;
    auto* active = focused();
    if (active && (!active->interactive() || !active->within(*root.focusScope()))) focus(nullptr);
    syncCursor();
    list.clear();
    Painter p(list);
    fill(p, root.bounds, theme.window);
    root.paintTree(p, *this);
    paintTooltip(p, w, h);
}

std::string_view UiContext::tooltipText(const Widget& w) const {
    return w.tooltip;
}

void UiContext::cancelTooltip() {
    if (tooltipTimer_ && loop) loop->cancelTimer(tooltipTimer_);
    tooltipTimer_ = 0;
    tooltipReady_ = false;
}

void UiContext::scheduleTooltip(Widget* target) {
    cancelTooltip();
    if (!target || tooltipText(*target).empty()) return;
    if (!loop) {
        tooltipReady_ = true;
        return;
    }
    WeakRef<UiContext> self(*this);
    tooltipTimer_ = loop->addTimer(450, false, [self] {
        self.invoke([](UiContext& c) {
            c.tooltipTimer_ = 0;
            c.tooltipReady_ = true;
            if (c.window) c.window->requestFrame();
        });
    });
}

void UiContext::paintTooltip(Painter& p, float w, float h) {
    if (!tooltipReady_) return;
    auto* tip = hovered();
    if (!tip || !tip->interactive()) return;
    auto label = tooltipText(*tip);
    if (label.empty()) return;
    float tw = std::min(w, std::ceil(width(label)) + 20.f);
    float ty = tip->bounds.bottom() + 4;
    if (ty + 28 > h && tip->bounds.y >= 32) ty = tip->bounds.y - 32;
    RectF b{std::clamp(tip->bounds.x, 0.f, std::max(0.f, w - tw)), std::clamp(ty, 0.f, std::max(0.f, h - 28)),
            tw, 28};
    p.setSemanticId(semanticHash(tip->semanticId));
    fill(p, b, theme.tooltip, 5);
    outline(p, b, theme.border, 5);
    text(p, inset(b, 10, 0), label, theme.onTooltip, 14, false, tw >= w - 1.f);
}

void UiContext::destroyLater(Widget& w) {
    if (!w.parent()) return;
    w.visible = false;
    deferred_.emplace_back(w);
    if (focused() && focused()->within(w)) focus(nullptr);
    if (captured() && captured()->within(w)) cancelCapture();
    if (hovered() && hovered()->within(w)) hover(nullptr);
    syncCursor();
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
    if (target == hovered()) return;
    hover_.invoke([](Widget& w) { w.hovered = false; });
    hover_ = weak(target);
    if (target) target->hovered = true;
    scheduleTooltip(target);
}

void UiContext::cancelCapture() {
    auto old = std::exchange(capture_, {});
    old.invoke([](Widget& w) { w.onCancel(); });
    if (old.alive()) syncCursor();
}

void UiContext::syncCursor() {
    if (!window) return;
    auto* target = hovered();
    auto* grab = captured();
    if (grab && grab->cursorShape() == window::CursorShape::Grabbing) target = grab;
    auto shape = target && target->interactive() ? target->cursorShape() : window::CursorShape::Default;
    if (shape == lastCursor_) return;
    lastCursor_ = shape;
    window->setCursor(shape);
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
    syncCursor();
    if (used && window) window->requestFrame();
    return used;
}

bool UiContext::handle(Widget& root, const PointerButtonEvent& e) {
    cancelTooltip();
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
    // A native leave is not a drag motion or a text selection endpoint.
    if (e.x == -1e9f && e.y == -1e9f) {
        cancelCapture();
        return true;
    }
    auto* target = captured() ? captured() : hit;
    return bubble(target, [&](Widget& w) { return w.onMove(e, *this); }) || changed;
}

bool UiContext::handle(Widget& root, const ScrollEvent& e) {
    cancelTooltip();
    return bubble(root.hitTest(e.x, e.y), [&](Widget& w) { return w.onScroll(e, *this); });
}

bool UiContext::handle(Widget& root, const KeyEvent& e) {
    cancelTooltip();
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
