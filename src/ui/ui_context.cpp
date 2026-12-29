// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/overlays.h>
#include <nuski/ui/text_controls.h>
#include "text_metrics.h"
#include "../gfx/draw_replay.h"

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <type_traits>
#include <typeinfo>
#include <utility>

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

void collectStops(Widget& w, std::vector<Widget*>& stops) {
    if (!w.visible || !w.states.enabled) return;
    if (w.focusable()) stops.push_back(&w);
    for (auto& child : w.children())
        collectStops(*child, stops);
}

std::vector<Widget*> tabStops(Widget& scope) {
    std::vector<Widget*> stops;
    collectStops(scope, stops);
    if (stops.size() > 1 && stops.front() == &scope) stops.erase(stops.begin());
    return stops;
}

Widget* firstStopWithin(const Widget& ancestor, const std::vector<Widget*>& stops) {
    for (auto* w : stops)
        if (w->within(ancestor)) return w;
    return nullptr;
}

Widget* dialogStop(ModalDialog& dialog, const std::vector<Widget*>& stops) {
    // The titlebar close button is a fallback only when it is the sole stop.
    if (stops.size() == 1) return stops.front();
    for (auto* w : stops) {
        auto* button = dynamic_cast<Button*>(w);
        if (button && button->variant == ButtonVariant::Primary && w->within(dialog.buttonBar)) return w;
    }
    if (auto* body = firstStopWithin(dialog.body, stops)) return body;
    return firstStopWithin(dialog.buttonBar, stops);
}

Widget* preferredStop(ModalDialog* dialog, const std::vector<Widget*>& stops) {
    if (dialog) {
        auto* explicitTarget = observe(dialog->initialFocus);
        if (std::find(stops.begin(), stops.end(), explicitTarget) != stops.end()) return explicitTarget;
    }
    for (auto* w : stops) {
        auto* edit = dynamic_cast<LineEdit*>(w);
        if (edit && !edit->readOnly) return edit;
    }
    return nullptr;
}

Widget* initialStop(Widget& scope) {
    const auto stops = tabStops(scope);
    auto* dialog = dynamic_cast<ModalDialog*>(&scope);
    if (auto* preferred = preferredStop(dialog, stops)) return preferred;
    if (dialog) return dialogStop(*dialog, stops);
    if (scope.role == SemanticRole::Menu && scope.focusable()) return &scope;
    return stops.empty() ? nullptr : stops.front();
}

bool isShortcut(const KeyEvent& e) {
    return (e.mods & (window::ModCtrl | window::ModAlt | window::ModSuper)) != 0;
}

bool isTraversal(const KeyEvent& e) {
    return e.key == Key::Tab && !isShortcut(e);
}

bool consumeTab(UiContext& ctx, Widget& scope, const KeyEvent& e) {
    auto* w = ctx.focused();
    return w && w->within(scope) && w->interactive() && w->onKey(e, ctx);
}

bool isNavigation(const KeyEvent& e) {
    constexpr std::array keys{Key::Left, Key::Right, Key::Up, Key::Down,
                              Key::Home, Key::End, Key::PageUp, Key::PageDown};
    return !isShortcut(e) && std::find(keys.begin(), keys.end(), e.key) != keys.end();
}

std::uint64_t layoutHash(const Widget& w, std::uint64_t hash) {
    if (!w.visible) return hash;
    auto mix = [&](std::uint32_t v) { hash = (hash ^ v) * 1099511628211ull; };
    mix(static_cast<std::uint32_t>(w.nodeId()));
    mix(static_cast<std::uint32_t>(w.nodeId() >> 32));
    for (unsigned char ch : w.semanticId) mix(ch);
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

template <class Handler> bool bubbleWithin(Widget* w, Widget& scope, Handler send) {
    const WeakRef<Widget> scopeRef(scope);
    while (w) {
        auto* boundary = observe(scopeRef);
        if (!boundary || !w->within(*boundary)) return false;
        const bool atBoundary = w == boundary;
        auto parent = atBoundary ? WeakRef<Widget>{} : weak(w->parent());
        if (w->interactive() && send(*w)) return true;
        w = observe(parent);
    }
    return false;
}

bool handleOverlayEscape(UiContext& ctx, Widget* scope, Widget& root, NodeId scopeId,
                         const KeyEvent& e) {
    if (e.key != Key::Escape || !scope || scope == &root) return false;
    auto* stack = OverlayStack::ancestor(*scope);
    if (!stack || !stack->within(root) || !stack->interactive()) return false;
    return stack->onKey(e, ctx) || root.focusScope()->nodeId() != scopeId;
}

template <class Image> bool validPixels(const Image& image, unsigned channels) {
    return image.width <= gfx::SkylineAtlas::maxSize && image.height <= gfx::SkylineAtlas::maxSize &&
           image.pixels.size() == image.width * image.height * channels;
}
std::string_view fallbackGlyphText(char32_t cp, const gfx::FontCollection& fonts) {
    if (cp == 0x25CF) return fonts.hasGlyph(0x2022) ? "\xe2\x80\xa2" : "*";
    constexpr std::pair<char32_t, std::string_view> table[]{
        {0x2026, "..."}, {0x2013, "-"},  {0x2014, "-"},  {0x2190, "<-"}, {0x2192, "->"},
        {0x2191, "^"},   {0x2193, "v"},  {0x2022, "-"},  {0x00B7, "-"},  {0x2713, "*"},
        {0x2714, "*"},
    };
    for (auto [code, repl] : table)
        if (code == cp) return repl;
    return {};
}

std::optional<std::string> sanitizeForFont(std::string_view s, const gfx::FontCollection& fonts) {
    std::optional<std::string> out;
    size_t pos = 0;
    while (pos < s.size()) {
        auto sc = gfx::decodeUtf8(s, pos);
        if (sc.codepoint > 127 && !fonts.hasGlyph(sc.codepoint)) {
            if (auto repl = fallbackGlyphText(sc.codepoint, fonts); !repl.empty()) {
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

bool validRasterRequest(float px, unsigned phase) {
    return px > 0.f && std::isfinite(px) && phase < 4;
}

std::uint64_t quantizeGlyphPx(float px) noexcept {
    return static_cast<std::uint64_t>(std::clamp<long long>(std::llround(double(px) * 64.0), 0, 0xfffff));
}

std::uint64_t packGlyphKey(std::uint32_t faceId, std::uint16_t glyphId, std::uint64_t pxQ,
                           unsigned phase, bool monospace) noexcept {
    return (static_cast<std::uint64_t>(monospace) << 63) |
           (static_cast<std::uint64_t>(faceId & 0x1ffffffu) << 38) |
           (static_cast<std::uint64_t>(glyphId) << 22) |
           ((pxQ & 0xfffffu) << 2) |
           static_cast<std::uint64_t>(phase & 0x3u);
}

struct ColorGlyphImage {
    gfx::Image image;
    int left{}, top{};
};

struct TintedLayer {
    gfx::GlyphBitmap bitmap;
    gfx::Rgba8 color;
};

struct IntBounds {
    int x0{std::numeric_limits<int>::max()}, y0{std::numeric_limits<int>::max()};
    int x1{std::numeric_limits<int>::min()}, y1{std::numeric_limits<int>::min()};
};

void extendBounds(IntBounds& bounds, const gfx::GlyphBitmap& bitmap) {
    const int top = -bitmap.bearing_y;
    bounds.x0 = std::min(bounds.x0, bitmap.bearing_x);
    bounds.y0 = std::min(bounds.y0, top);
    bounds.x1 = std::max(bounds.x1, bitmap.bearing_x + bitmap.width);
    bounds.y1 = std::max(bounds.y1, top + bitmap.height);
}

IntBounds colorLayerBounds(std::span<const TintedLayer> layers) {
    IntBounds bounds;
    for (const auto& layer : layers) extendBounds(bounds, layer.bitmap);
    return bounds;
}

bool validColorBounds(const IntBounds& bounds, unsigned& width, unsigned& height) {
    if (bounds.x0 >= bounds.x1 || bounds.y0 >= bounds.y1) return false;
    width = unsigned(bounds.x1 - bounds.x0);
    height = unsigned(bounds.y1 - bounds.y0);
    return width <= gfx::SkylineAtlas::maxSize && height <= gfx::SkylineAtlas::maxSize;
}

gfx::Rgba8 colorLayerInk(const gfx::ColorLayer& layer, gfx::Rgba8 foreground) {
    if (layer.palette_entry == 0xffff) return foreground;
    return {layer.rgba[0], layer.rgba[1], layer.rgba[2], layer.rgba[3]};
}

std::vector<TintedLayer> rasterizeColorLayers(const gfx::FontFace& face, std::uint16_t glyph,
                                              float px, gfx::Rgba8 foreground) {
    std::vector<TintedLayer> result;
    for (const auto& layer : face.colorLayers(glyph)) {
        auto bitmap = face.rasterize(layer.glyph_id, px, 0);
        if (bitmap.width <= 0 || bitmap.height <= 0) continue;
        result.push_back({std::move(bitmap), colorLayerInk(layer, foreground)});
    }
    return result;
}

void compositeColorLayer(std::vector<double>& output, unsigned width, const TintedLayer& layer,
                         int dx, int dy) {
    const auto& bitmap = layer.bitmap;
    for (int y = 0; y < bitmap.height; ++y) {
        for (int x = 0; x < bitmap.width; ++x) {
            const double coverage = bitmap.alpha[size_t(y) * bitmap.width + x] / 255.0;
            const double alpha = coverage * layer.color.a / 255.0;
            const size_t at = (size_t(y + dy) * width + size_t(x + dx)) * 4;
            const double inverse = 1.0 - alpha;
            output[at] = layer.color.r / 255.0 * alpha + output[at] * inverse;
            output[at + 1] = layer.color.g / 255.0 * alpha + output[at + 1] * inverse;
            output[at + 2] = layer.color.b / 255.0 * alpha + output[at + 2] * inverse;
            output[at + 3] = alpha + output[at + 3] * inverse;
        }
    }
}

uint8_t compositeByte(double value) {
    return static_cast<uint8_t>(std::clamp(std::lround(value * 255.0), 0l, 255l));
}

gfx::Image finishComposite(const std::vector<double>& premul, unsigned width, unsigned height) {
    gfx::Image result{width, height, std::vector<uint8_t>(premul.size())};
    for (size_t at = 0; at < premul.size(); at += 4) {
        const double alpha = std::clamp(premul[at + 3], 0.0, 1.0);
        const double divisor = std::max(alpha, 1e-9);
        result.pixels[at] = compositeByte(premul[at] / divisor);
        result.pixels[at + 1] = compositeByte(premul[at + 1] / divisor);
        result.pixels[at + 2] = compositeByte(premul[at + 2] / divisor);
        result.pixels[at + 3] = compositeByte(alpha);
    }
    return result;
}

std::optional<ColorGlyphImage> compositeColorLayers(std::span<const TintedLayer> layers) {
    const auto bounds = colorLayerBounds(layers);
    unsigned width = 0, height = 0;
    if (!validColorBounds(bounds, width, height)) return std::nullopt;
    std::vector<double> premul(size_t(width) * height * 4);
    for (const auto& layer : layers) {
        compositeColorLayer(premul, width, layer, layer.bitmap.bearing_x - bounds.x0,
                            -layer.bitmap.bearing_y - bounds.y0);
    }
    return ColorGlyphImage{finishComposite(premul, width, height), bounds.x0, -bounds.y0};
}

struct PremulSample {
    double r{}, g{}, b{}, a{};
};

PremulSample premulAt(const gfx::Image& image, int x, int y) {
    x = std::clamp(x, 0, int(image.width) - 1);
    y = std::clamp(y, 0, int(image.height) - 1);
    const size_t at = (size_t(y) * image.width + size_t(x)) * 4;
    const double alpha = image.pixels[at + 3] / 255.0;
    return {image.pixels[at] * alpha, image.pixels[at + 1] * alpha,
            image.pixels[at + 2] * alpha, alpha};
}

PremulSample mixSamples(PremulSample a, PremulSample b, double t) {
    return {std::lerp(a.r, b.r, t), std::lerp(a.g, b.g, t),
            std::lerp(a.b, b.b, t), std::lerp(a.a, b.a, t)};
}

PremulSample bilinearSample(const gfx::Image& image, double x, double y) {
    x = std::clamp(x, 0.0, double(image.width) - 1);
    y = std::clamp(y, 0.0, double(image.height) - 1);
    const int x0 = int(std::floor(x));
    const int y0 = int(std::floor(y));
    const int x1 = std::min(x0 + 1, int(image.width) - 1);
    const int y1 = std::min(y0 + 1, int(image.height) - 1);
    const auto top = mixSamples(premulAt(image, x0, y0), premulAt(image, x1, y0), x - x0);
    const auto bottom = mixSamples(premulAt(image, x0, y1), premulAt(image, x1, y1), x - x0);
    return mixSamples(top, bottom, y - y0);
}

uint8_t sampleByte(double value) {
    return static_cast<uint8_t>(std::clamp(std::lround(value), 0l, 255l));
}

void writeSample(std::vector<uint8_t>& pixels, size_t at, PremulSample sample) {
    const double alpha = std::clamp(sample.a, 0.0, 1.0);
    const double divisor = std::max(alpha, 1e-9);
    pixels[at] = sampleByte(sample.r / divisor);
    pixels[at + 1] = sampleByte(sample.g / divisor);
    pixels[at + 2] = sampleByte(sample.b / divisor);
    pixels[at + 3] = sampleByte(alpha * 255.0);
}

gfx::Image resampleBitmapImage(const gfx::Image& source, unsigned width, unsigned height) {
    gfx::Image result{width, height, std::vector<uint8_t>(size_t(width) * height * 4)};
    for (unsigned y = 0; y < height; ++y) {
        const double sy = (double(y) + 0.5) * source.height / height - 0.5;
        for (unsigned x = 0; x < width; ++x) {
            const double sx = (double(x) + 0.5) * source.width / width - 0.5;
            writeSample(result.pixels, (size_t(y) * width + x) * 4, bilinearSample(source, sx, sy));
        }
    }
    return result;
}

bool validScaledDim(double value) noexcept {
    return std::isfinite(value) && value <= 4096.0;
}

std::optional<ColorGlyphImage> scaleBitmapStrike(gfx::BitmapStrike strike, double target) {
    if (!strike.ppem || !std::isfinite(target) || target <= 0.0) {
        return ColorGlyphImage{std::move(strike.image), strike.bearing_x, strike.bearing_y};
    }
    const double factor = target / strike.ppem;
    const double scaledW = std::round(strike.image.width * factor);
    const double scaledH = std::round(strike.image.height * factor);
    if (!validScaledDim(scaledW) || !validScaledDim(scaledH)) return std::nullopt;
    const unsigned width = unsigned(std::max(1.0, scaledW));
    const unsigned height = unsigned(std::max(1.0, scaledH));
    const int bearingX = int(std::clamp(std::round(strike.bearing_x * factor), -1e6, 1e6));
    const int bearingY = int(std::clamp(std::round(strike.bearing_y * factor), -1e6, 1e6));
    if (width != strike.image.width || height != strike.image.height) {
        strike.image = resampleBitmapImage(strike.image, width, height);
    }
    return ColorGlyphImage{std::move(strike.image), bearingX, bearingY};
}

std::optional<ColorGlyphImage> rasterizeColorGlyph(const gfx::FontFace& face, std::uint16_t glyph,
                                                   float px, gfx::Rgba8 foreground) {
    if (auto strike = face.bitmapStrike(glyph, px); strike && validPixels(strike->image, 4)) {
        return scaleBitmapStrike(std::move(*strike), px);
    }
    const auto layers = rasterizeColorLayers(face, glyph, px, foreground);
    return compositeColorLayers(layers);
}

std::string colorGlyphKey(const gfx::FontFace& face, std::uint32_t faceId, std::uint16_t glyph,
                          std::uint64_t pxQ, gfx::Rgba8 ink, bool monospace) {
    std::string key = "cg/";
    key += std::to_string(face.revision()) + ":" + std::to_string(faceId);
    key += ":" + std::to_string(glyph) + ":" + std::to_string(pxQ);
    key += ":" + std::to_string(ink.pack()) + ":" + std::to_string(monospace);
    return key;
}

std::uint64_t mixGlyphKey(std::uint64_t k) noexcept {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ull;
    k ^= k >> 33;
    return k;
}

void countMissingGlyphs(const gfx::ShapedRun& run, std::uint64_t& missingGlyphs) noexcept {
    for (const auto& g : run.glyphs) {
        if (g.glyph_id == 0) ++missingGlyphs;
    }
}

std::uint32_t floatBits(float v) noexcept {
    return std::bit_cast<std::uint32_t>(v == 0.f ? 0.f : v);
}

bool textFitsBox(RectF box, const gfx::ShapedRun& run, const gfx::FontMetrics& m, float px) {
    if (run.width() > double(box.width)) return false;
    float lineH = m.units_per_em ? float(m.ascent - m.descent) * px / m.units_per_em : px;
    return lineH <= box.height;
}

bool usableMaskImage(const std::optional<gfx::MaskImage>& image) noexcept {
    return image && image->width != 0 && image->height != 0;
}

std::string iconMaskKey(const std::string& key, bool provider, unsigned px) {
    if (!provider) return key;
    return key + "@" + std::to_string(px);
}

void drawTextRun(Painter& p, GlyphAtlasCache& glyphs, RectF clip, const gfx::ShapedRun& run,
                 float x, float baseline, float px, Color color, bool needClip) {
    if (needClip) p.pushClip(clip);
    glyphs.draw(p, run, x, baseline, px, color);
    if (needClip) p.popClip();
}

enum class RetainedKind : std::uint8_t { FlexBox, Label, Button };

using PageMask = std::array<std::uint64_t, 4>;

void markUsed(PageMask& pages, std::uint8_t page) {
    pages[page / 64] |= std::uint64_t{1} << (page % 64);
}

template<class Visit>
bool visitUsedPages(const PageMask& pages, Visit visit) {
    for (unsigned i = 0; i < pages.size(); ++i) {
        for (auto bits = pages[i]; bits; bits &= bits - 1) {
            if (!visit(i * 64 + static_cast<unsigned>(std::countr_zero(bits)))) return false;
        }
    }
    return true;
}

struct AtlasSnapshot {
    struct Page {
        std::uint64_t epoch, content;
        unsigned size;
        bool operator==(const Page&) const = default;
    };
    std::uint64_t identity{};
    std::vector<Page> pages;

    static Page read(const gfx::SkylineAtlas& atlas, unsigned page) {
        return {atlas.pageEpoch(page), atlas.pageContentEpoch(page), atlas.pageSize(page)};
    }

    void capture(const gfx::SkylineAtlas& atlas, const PageMask& used) {
        identity = atlas.identity();
        pages.clear();
        visitUsedPages(used, [&](unsigned page) {
            pages.push_back(read(atlas, page));
            atlas.touchPage(page);
            return true;
        });
    }

    bool matches(const gfx::SkylineAtlas& atlas, const PageMask& used) const noexcept {
        if (atlas.identity() != identity) return false;
        std::size_t index = 0;
        return visitUsedPages(used, [&](unsigned page) {
            return index < pages.size() && pages[index++] == read(atlas, page);
        }) && index == pages.size();
    }
};

void touchUsedPages(const gfx::SkylineAtlas& atlas, const PageMask& used) {
    visitUsedPages(used, [&](unsigned page) {
        atlas.touchPage(page);
        return true;
    });
}

struct RetainedNode {
    Widget* ptr{};
    NodeId nodeId{};
    LayoutDirection layoutDirection{};
    bool overlay{};
    Widget* parent{};
    std::size_t childCount{};
    std::uint64_t structureVersion{};
    bool sensitiveData{};
    RetainedKind kind{RetainedKind::FlexBox};
    SemanticRole role{SemanticRole::Panel};
    SemanticStates states{};
    FocusPolicy focusPolicy{};
    FocusVisual focusVisual{};
    std::uint8_t focusCornerRadius{};
    bool visible{};
    bool hovered{};
    bool allowElide{};
    bool painted{};
    bool textTruncated{};
    float flexGrow{};
    float flexShrink{};
    SizeF preferred{};
    SizeF minSize{};
    SizeF maxSize{};
    RectF bounds{};
    RectF clippedBounds{};
    std::string semanticId;
    std::string accessibleName;
    std::string value;
    std::string tooltip;
    Direction direction{Direction::Row};
    Align align{Align::Stretch};
    Justify justify{Justify::Start};
    float gap{};
    float padding{};
    gfx::EdgeInsets insets{};
    bool wrap{};
    float fontSize{};
    bool secondary{};
    bool wordWrap{};
    ButtonVariant variant{ButtonVariant::Tonal};
    ButtonSize buttonSize{ButtonSize::Regular};
    std::optional<ButtonStylePreset> buttonStyleOverride;
    bool isDefault{};
    bool centered{true};
};

bool sameFloat(float a, float b) noexcept {
    return !std::isnan(a) && std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

bool sameSize(SizeF a, SizeF b) noexcept {
    return sameFloat(a.width, b.width) && sameFloat(a.height, b.height);
}

bool sameRect(RectF a, RectF b) noexcept {
    return sameFloat(a.x, b.x) && sameFloat(a.y, b.y) &&
           sameFloat(a.width, b.width) && sameFloat(a.height, b.height);
}

bool sameInsets(gfx::EdgeInsets a, gfx::EdgeInsets b) noexcept {
    return sameFloat(a.left, b.left) && sameFloat(a.top, b.top) &&
           sameFloat(a.right, b.right) && sameFloat(a.bottom, b.bottom);
}

bool sameStates(const SemanticStates& a, const SemanticStates& b) noexcept {
    return a.enabled == b.enabled && a.focusable == b.focusable && a.focused == b.focused &&
           a.checked == b.checked && a.selected == b.selected && a.expanded == b.expanded &&
           a.pressed == b.pressed;
}

bool sameTheme(const ThemeTokens& a, const ThemeTokens& b) noexcept {
    static_assert(std::has_unique_object_representations_v<ThemeTokens>);
    return std::memcmp(&a, &b, sizeof(ThemeTokens)) == 0;
}

struct AtlasEpochSnapshot {
    std::uint64_t identity{};
    unsigned pageCount{};
    std::array<std::uint64_t, 256> epochs{};
};

AtlasEpochSnapshot snapshotAtlasEpochs(const gfx::SkylineAtlas& atlas) {
    AtlasEpochSnapshot snap;
    snap.identity = atlas.identity();
    snap.pageCount = atlas.pageCount();
    for (unsigned i = 0; i < snap.pageCount; ++i) {
        snap.epochs[i] = atlas.pageEpoch(i);
    }
    return snap;
}

bool atlasEvictedSince(const gfx::SkylineAtlas& atlas, const AtlasEpochSnapshot& before) noexcept {
    if (atlas.identity() != before.identity || atlas.pageCount() < before.pageCount) return true;
    for (unsigned i = 0; i < before.pageCount; ++i) {
        if (atlas.pageEpoch(i) != before.epochs[i]) return true;
    }
    return false;
}

struct PaintAtlasEpochs {
    AtlasEpochSnapshot masks;
    AtlasEpochSnapshot sprites;

    static PaintAtlasEpochs capture(const gfx::SkylineAtlas& maskAtlas,
                                    const gfx::SkylineAtlas& spriteAtlas) {
        return {snapshotAtlasEpochs(maskAtlas), snapshotAtlasEpochs(spriteAtlas)};
    }
    bool evicted(const gfx::SkylineAtlas& maskAtlas,
                 const gfx::SkylineAtlas& spriteAtlas) const noexcept {
        return atlasEvictedSince(maskAtlas, masks) || atlasEvictedSince(spriteAtlas, sprites);
    }
};

std::optional<RetainedKind> classifyRetainedWidget(const Widget& w) noexcept {
    const auto& ti = typeid(w);
    if (ti == typeid(FlexBox)) return RetainedKind::FlexBox;
    if (ti == typeid(Label)) return RetainedKind::Label;
    // The indeterminate indicator depends on the event loop clock.
    if (ti == typeid(Button) && !static_cast<const Button&>(w).loading() &&
        !static_cast<const Button&>(w).hasMask()) return RetainedKind::Button;
    return std::nullopt;
}

void captureSpecificFields(const Widget& w, RetainedNode& node) noexcept {
    if (node.kind == RetainedKind::FlexBox) {
        const auto& box = static_cast<const FlexBox&>(w);
        node.direction = box.direction;
        node.align = box.align;
        node.justify = box.justify;
        node.gap = box.gap;
        node.padding = box.padding;
        node.insets = box.insets;
        node.wrap = box.wrap;
    } else if (node.kind == RetainedKind::Label) {
        const auto& lbl = static_cast<const Label&>(w);
        node.fontSize = lbl.fontSize;
        node.secondary = lbl.secondary;
        node.wordWrap = lbl.wordWrap;
    } else {
        const auto& btn = static_cast<const Button&>(w);
        node.variant = btn.variant;
        node.buttonSize = btn.buttonSize;
        node.buttonStyleOverride = btn.buttonStyleOverride;
        node.isDefault = btn.isDefault;
        node.centered = btn.centered;
    }
}

void captureCommonFields(Widget& w, RetainedKind kind, std::uint64_t version, bool painted,
                         RetainedNode& node) {
    node.ptr = &w;
    node.nodeId = w.nodeId();
    node.layoutDirection = w.layoutDirection;
    node.overlay = w.isDevToolsOverlay;
    node.parent = w.parent();
    node.childCount = w.children().size();
    node.structureVersion = version;
    node.sensitiveData = w.sensitiveData;
    node.kind = kind;
    node.role = w.role;
    node.states = w.states;
    node.focusPolicy = w.focusPolicy;
    node.focusVisual = w.focusVisual;
    node.focusCornerRadius = w.focusCornerRadius;
    node.visible = w.visible;
    node.hovered = w.hovered;
    node.allowElide = w.allowElide;
    node.painted = painted;
    node.textTruncated = w.textTruncated;
    node.flexGrow = w.flexGrow;
    node.flexShrink = w.flexShrink;
    node.preferred = w.preferred;
    node.minSize = w.minSize;
    node.maxSize = w.maxSize;
    node.bounds = w.bounds;
    node.clippedBounds = w.clippedBounds;
    node.semanticId = w.semanticId;
    node.accessibleName = w.accessibleName;
    node.value = w.value;
    node.tooltip = w.tooltip;
    captureSpecificFields(w, node);
}

bool matchesFlexFields(const FlexBox& box, const RetainedNode& snap) noexcept {
    return box.direction == snap.direction && box.align == snap.align &&
           box.justify == snap.justify && box.wrap == snap.wrap &&
           sameFloat(box.gap, snap.gap) && sameFloat(box.padding, snap.padding) &&
           sameInsets(box.insets, snap.insets);
}

bool matchesSpecificFields(const Widget& w, const RetainedNode& snap) noexcept {
    if (snap.kind == RetainedKind::FlexBox) {
        return matchesFlexFields(static_cast<const FlexBox&>(w), snap);
    }
    if (snap.kind == RetainedKind::Label) {
        const auto& lbl = static_cast<const Label&>(w);
        return sameFloat(lbl.fontSize, snap.fontSize) && lbl.secondary == snap.secondary &&
               lbl.wordWrap == snap.wordWrap;
    }
    const auto& btn = static_cast<const Button&>(w);
    return btn.variant == snap.variant && btn.buttonSize == snap.buttonSize && btn.centered == snap.centered &&
           btn.buttonStyleOverride == snap.buttonStyleOverride && btn.isDefault == snap.isDefault;
}

bool matchesGeometryFields(const Widget& w, const RetainedNode& snap) noexcept {
    return sameFloat(w.flexGrow, snap.flexGrow) && sameFloat(w.flexShrink, snap.flexShrink) &&
           sameSize(w.preferred, snap.preferred) && sameSize(w.minSize, snap.minSize) &&
           sameSize(w.maxSize, snap.maxSize) && sameRect(w.bounds, snap.bounds) &&
           sameRect(w.clippedBounds, snap.clippedBounds);
}

bool matchesTextFields(const Widget& w, const RetainedNode& snap) noexcept {
    return w.semanticId == snap.semanticId && w.accessibleName == snap.accessibleName &&
           w.value == snap.value && w.tooltip == snap.tooltip;
}

bool matchesIdentity(const Widget& w, std::uint64_t version, const RetainedNode& snap) noexcept {
    return w.nodeId() == snap.nodeId && &w == snap.ptr && w.parent() == snap.parent &&
           w.children().size() == snap.childCount && version == snap.structureVersion;
}

bool matchesFocusFields(const Widget& w, const RetainedNode& snap) noexcept {
    return w.focusPolicy == snap.focusPolicy && w.focusVisual == snap.focusVisual &&
           w.focusCornerRadius == snap.focusCornerRadius;
}

bool matchesCommonFlags(const Widget& w, const RetainedNode& snap) noexcept {
    return w.layoutDirection == snap.layoutDirection && w.isDevToolsOverlay == snap.overlay &&
           w.sensitiveData == snap.sensitiveData && w.role == snap.role && w.allowElide == snap.allowElide &&
           matchesFocusFields(w, snap);
}

bool inheritsPaint(const Widget& w, const RetainedNode& snap) noexcept {
    return w.layoutDirection == snap.layoutDirection && w.states.enabled == snap.states.enabled &&
           sameRect(w.clippedBounds, snap.clippedBounds);
}

// Value and tooltip text are semantic metadata on these three exact types.
// Neither affects their drawing while the tooltip overlay is inactive.
bool sameDrawing(const Widget& w, const RetainedNode& prev) noexcept {
    return matchesCommonFlags(w, prev) && w.visible == prev.visible && w.hovered == prev.hovered &&
           sameStates(w.states, prev.states) && matchesGeometryFields(w, prev) &&
           w.accessibleName == prev.accessibleName && matchesSpecificFields(w, prev);
}

bool matchesWidgetFields(const Widget& w, const RetainedNode& prev) noexcept {
    return sameDrawing(w, prev) && w.semanticId == prev.semanticId &&
           w.value == prev.value && w.tooltip == prev.tooltip;
}

bool sameIntrinsicSize(const Widget& w, const RetainedNode& prev) {
    if (prev.kind == RetainedKind::FlexBox) return matchesFlexFields(static_cast<const FlexBox&>(w), prev);
    if (w.accessibleName != prev.accessibleName) return false;
    if (prev.kind == RetainedKind::Label) {
        const auto& label = static_cast<const Label&>(w);
        return sameFloat(label.fontSize, prev.fontSize) && label.wordWrap == prev.wordWrap;
    }
    const auto& button = static_cast<const Button&>(w);
    return button.buttonSize == prev.buttonSize && button.buttonStyleOverride == prev.buttonStyleOverride;
}

bool sameSemantics(const Widget& w, const RetainedNode& prev) {
    return matchesCommonFlags(w, prev) && sameStates(w.states, prev.states) &&
           matchesTextFields(w, prev) && w.visible == prev.visible &&
           sameRect(w.bounds, prev.bounds) && sameRect(w.clippedBounds, prev.clippedBounds);
}

bool canCaptureRetained(bool tooltipReady, float w, float h, std::size_t primCount) noexcept {
    constexpr std::size_t kMaxRetainedPrimBytes = 2u * 1024u * 1024u;
    return !tooltipReady && !std::isnan(w) && !std::isnan(h) &&
           primCount * sizeof(gfx::DrawPrim) <= kMaxRetainedPrimBytes;
}

float sanitizeScale(float factor) noexcept {
    return std::isfinite(factor) && factor > 0 ? factor : 1.f;
}

float sanitizeDimension(float v) noexcept {
    return std::isfinite(v) && v > 0.f ? v : 0.f;
}

bool isFiniteRect(RectF b) noexcept {
    return std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.width) && std::isfinite(b.height);
}

bool validTargetInScope(const Widget* w, const Widget& scope) {
    return w && w->interactive() && w->within(scope);
}

bool validPressTarget(const Widget* hit, const Widget* scopeBefore, const Widget* scopeAfter) {
    if (!hit || !hit->interactive() || !scopeAfter) return false;
    if (hit->within(*scopeAfter)) return true;
    return scopeBefore == scopeAfter && hit == scopeAfter->parent();
}

bool canReceiveFocus(const Widget* w) {
    return w && w->focusable() && w->interactive();
}

bool preservesPointerFocus(const Widget* hit) {
    for (auto* w = hit; w; w = w->parent())
        if (w->role == SemanticRole::MenuBar || w->role == SemanticRole::ToolBar ||
            w->role == SemanticRole::MenuItem) return true;
    return false;
}

struct ScopedFlag {
    bool& flag;
    bool prev;
    explicit ScopedFlag(bool& f) noexcept : flag(f), prev(std::exchange(f, true)) {}
    ~ScopedFlag() { flag = prev; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;
};

struct ScopedStringWipe {
    std::string& value;
    explicit ScopedStringWipe(std::string& s) noexcept : value(s) {}
    ~ScopedStringWipe() { window::detail::wipeString(value); }
    ScopedStringWipe(const ScopedStringWipe&) = delete;
    ScopedStringWipe& operator=(const ScopedStringWipe&) = delete;
};

double elapsedMicroseconds(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
}

std::size_t widgetTextBytes(const Widget& w) noexcept {
    return w.semanticId.size() + w.accessibleName.size() + w.value.size() + w.tooltip.size();
}

bool isNodePainted(const Widget& w, bool parentPainted) noexcept {
    return parentPainted && w.visible && !w.clippedBounds.empty();
}

bool shouldInvalidateRetained(bool recording, std::uint64_t allocBefore,
                              std::uint64_t evictionsBefore, const PaintAtlasEpochs& epochsBefore,
                              const GlyphAtlasCache& glyphs,
                              const SpriteAtlasCache& sprites) noexcept {
    return !recording || glyphs.allocationFailures != allocBefore ||
           glyphs.pageEvictions != evictionsBefore ||
           epochsBefore.evicted(glyphs.atlas, sprites.atlas);
}
} // namespace

namespace detail {
ScopedFlexScratch::ScopedFlexScratch(UiContext* c)
    : ctx(c), frame(ctx ? ctx->acquireFlexScratch() : local) {}

ScopedFlexScratch::~ScopedFlexScratch() {
    if (ctx) ctx->releaseFlexScratch();
}
} // namespace detail

struct UiContext::RetainedFrame {
    bool valid{};
    const Widget* root{};
    const Widget* rootParent{};
    RectF rootParentClippedBounds{};
    LayoutDirection parentDirection{};
    bool parentInteractive{};
    float width{};
    float height{};
    float scale{};
    std::uint64_t tokenRevision{}, controlStyleRevision{};
    std::uint64_t fontRevision{}, monoRevision{};
    std::uint64_t glyphMapGeneration{}, glyphResetGeneration{};
    LayoutDirection baseDirection{};
    std::string language;
    std::uint64_t missingGlyphDelta{};
    PageMask usedMaskPages{}, usedSpritePages{};
    AtlasSnapshot maskAtlas;
    AtlasSnapshot spriteAtlas;
    using Position = gfx::detail::DrawReplay::Position;
    struct PaintSpan {
        Position first, last;
        std::size_t end{};
        std::uint64_t missing{};
        bool reuse{}, layoutClean{}, measured{};
        float width{}, height{};
        SizeF result{};
    };
    struct Leaf {
        RetainedNode node;
        PaintSpan span;
        LayoutDirection direction{};
        RectF clip{};
        std::uint32_t tag{};
        bool enabled{};

        bool matches(const Widget& w, RectF parentClip, std::uint32_t sid) const {
            return node.nodeId == w.nodeId() && tag == sid && direction == w.resolvedDirection() &&
                   enabled == w.interactive() && sameRect(clip, parentClip) && matchesWidgetFields(w, node);
        }
    };
    std::vector<Leaf> leaves;
    std::vector<std::uint32_t> mixedIds;
    std::size_t nextId{};
    std::size_t leafBytes{};
    bool mixed{}, mixedAborted{}, semanticDirty{};
    std::vector<RetainedNode> nodes;
    std::vector<PaintSpan> spans;
    gfx::detail::DrawReplay replay;
    std::size_t next{};
    bool reuse{};

    bool canRecordLeaf(const Widget& w) const {
        constexpr std::size_t byteLimit = 2u * 1024u * 1024u;
        return !mixedAborted && next < 8192 && widgetTextBytes(w) <= byteLimit - leafBytes;
    }

    // Descendants can be the next dirty branch. Keep their slices relative to
    // the new frame even if a previous sibling changed length or clip count.
    void rebase(std::size_t index, Position start) {
        const auto old = spans[index].first;
        const auto shift = [&](Position& pos) {
            pos.prim = start.prim + (pos.prim - old.prim);
            pos.clip = start.clip + (pos.clip - old.clip);
        };
        next = spans[index].end;
        for (auto i = index; i < next; ++i) {
            auto& node = nodes[i];
            if (!node.painted) continue;
            node.ptr->textTruncated = node.textTruncated;
            shift(spans[i].first);
            shift(spans[i].last);
        }
    }

    gfx::DrawList drawList;

    void capturePages(const gfx::SkylineAtlas& masks, const gfx::SkylineAtlas& sprites) {
        usedMaskPages = {};
        usedSpritePages = {};
        for (const auto& p : drawList.prims()) {
            if (p.kind == unsigned(gfx::PrimKind::GlyphMask)) markUsed(usedMaskPages, p.atlas_page);
            if (p.kind == unsigned(gfx::PrimKind::SpriteRgba)) markUsed(usedSpritePages, p.atlas_page);
        }
        maskAtlas.capture(masks, usedMaskPages);
        spriteAtlas.capture(sprites, usedSpritePages);
    }

    bool matchesText(const GlyphAtlasCache& glyphs, std::uint64_t resets) const noexcept {
        const auto* mono = glyphs.monospaceFonts();
        return fontRevision == glyphs.fonts.revision() && monoRevision == (mono ? mono->revision() : 0) &&
               glyphResetGeneration == resets &&
               (!missingGlyphDelta || glyphMapGeneration == glyphs.glyphMapGeneration());
    }
};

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
    if (!isFiniteRect(phys) || phys.empty()) return false;
    const unsigned px = static_cast<unsigned>(
        std::clamp(std::lround(std::min(phys.width, phys.height)), 8L, 1024L));
    if (provider_ && cachedPx_ != px) {
        image_ = provider_(px);
        cachedPx_ = px;
    }
    if (!usableMaskImage(image_)) return false;
    auto region = c.glyphs.mask(iconMaskKey(key_, static_cast<bool>(provider_), px), *image_);
    if (!region) return false;
    float x = std::round(phys.x + (phys.width - image_->width) * 0.5f);
    float y = std::round(phys.y + (phys.height - image_->height) * 0.5f);
    p.drawGlyph({x, y, float(image_->width), float(image_->height)}, *region, c.rgba(color), 0u);
    return true;
}

void GlyphAtlasCache::clearGlyphTable() const noexcept {
    for (auto& slot : entries_) slot.occupied = false;
    entryCount_ = 0;
}

void GlyphAtlasCache::invalidateGlyphMap() const {
    clearGlyphTable();
    cacheRevision_ = fonts.revision();
    ++glyphResetGeneration_;
    ++glyphMapGeneration_;
}

void GlyphAtlasCache::syncFontRevision() const {
    const auto rev = fonts.revision();
    if (cacheRevision_ == rev) return;
    clearGlyphTable();
    cacheRevision_ = rev;
}

const GlyphAtlasCache::Glyph* GlyphAtlasCache::findGlyph(std::uint64_t key) const noexcept {
    if (entries_.empty()) return nullptr;
    const std::size_t mask = entries_.size() - 1;
    std::size_t idx = static_cast<std::size_t>(mixGlyphKey(key)) & mask;
    while (entries_[idx].occupied) {
        if (entries_[idx].key == key) {
            return entries_[idx].glyph.valid(atlas) ? &entries_[idx].glyph : nullptr;
        }
        idx = (idx + 1) & mask;
    }
    return nullptr;
}

void GlyphAtlasCache::rebuildGlyphTable(std::size_t minCap, bool prune) {
    std::size_t cap = entries_.empty() ? 256 : entries_.size();
    while (cap < minCap) cap <<= 1;
    std::vector<GlyphSlot> next(cap);
    const std::size_t mask = cap - 1;
    std::size_t live = 0;
    for (const auto& slot : entries_) {
        if (!slot.occupied || (prune && !slot.glyph.valid(atlas))) continue;
        std::size_t idx = static_cast<std::size_t>(mixGlyphKey(slot.key)) & mask;
        while (next[idx].occupied) idx = (idx + 1) & mask;
        next[idx] = slot;
        ++live;
    }
    entries_.swap(next);
    entryCount_ = live;
}

const GlyphAtlasCache::Glyph& GlyphAtlasCache::storeGlyph(std::uint64_t key, const Glyph& glyph) {
    if (entries_.empty() || (entryCount_ + 1) * 2 > entries_.size()) {
        rebuildGlyphTable(std::max<std::size_t>(256, entries_.size() * 2), false);
    }
    const std::size_t mask = entries_.size() - 1;
    std::size_t idx = static_cast<std::size_t>(mixGlyphKey(key)) & mask;
    while (entries_[idx].occupied && entries_[idx].key != key) {
        idx = (idx + 1) & mask;
    }
    if (!entries_[idx].occupied) ++entryCount_;
    entries_[idx] = GlyphSlot{key, glyph, true};
    ++glyphMapGeneration_;
    return entries_[idx].glyph;
}

static bool pagesReplaced(const gfx::SkylineAtlas& atlas, std::vector<std::uint64_t>& epochs) {
    const auto count = atlas.pageCount();
    bool replaced = count < epochs.size();
    epochs.resize(count);
    for (unsigned i = 0; i < count; ++i) {
        const auto old = std::exchange(epochs[i], atlas.pageEpoch(i));
        if (old && old != epochs[i]) replaced = true;
    }
    return replaced;
}

std::optional<gfx::AtlasRegion> GlyphAtlasCache::allocateAtlasRegion(unsigned w, unsigned h) {
    if (atlasIdentity_ != atlas.identity()) reset();
    // Include pages allocated directly through the public atlas before this call.
    while (prevPageEpochs_.size() < atlas.pageCount())
        prevPageEpochs_.push_back(atlas.pageEpoch(static_cast<unsigned>(prevPageEpochs_.size())));
    auto region = atlas.allocate(w, h);
    if (pagesReplaced(atlas, prevPageEpochs_)) {
        ++pageEvictions;
        if (entryCount_) rebuildGlyphTable(entries_.size(), true);
        std::erase_if(masks_, [this](const auto& item) { return !atlas.valid(item.second); });
        if (sprites_) sprites_->prune();
    }
    return region;
}

void GlyphAtlasCache::reset() {
    // The public atlas may be swapped out temporarily. Keep probe chains for
    // a restored atlas, validating each hit against its original page epoch.
    atlasIdentity_ = atlas.identity();
    masks_.clear();
    prevPageEpochs_.clear();
    ++glyphResetGeneration_;
}

void GlyphAtlasCache::setMaxPages(unsigned maxPages) {
    atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, std::clamp(maxPages, 4u, 16u));
    atlasIdentity_ = atlas.identity();
    masks_.clear();
    prevPageEpochs_.clear();
    invalidateGlyphMap();
}

void GlyphAtlasCache::setMonospaceFont(gfx::FontFace face) {
    monospaceFonts_.emplace(std::move(face));
    monospaceFonts_->enableSystemFallbacks();
    invalidateGlyphMap();
}

bool GlyphAtlasCache::drawColor(Painter& p, const gfx::FontFace& face, std::uint32_t faceId,
                                std::uint16_t glyphId, float, std::uint64_t pxQ, double x,
                                float baseline, int32_t offsetY, gfx::Rgba8 ink, bool monospace) {
    if (!sprites_ || !face.hasColorGlyph(glyphId)) return false;
    const float snappedPx = float(pxQ) / 64.f;
    const gfx::Rgba8 opaqueInk{ink.r, ink.g, ink.b, 255};
    const auto key = colorGlyphKey(face, faceId, glyphId, pxQ, opaqueInk, monospace);
    auto region = sprites_->find(key);
    auto& metrics = sprites_->colorGlyphs_;
    auto metric = metrics.find(key);
    if (!region || metric == metrics.end()) {
        const auto rendered = rasterizeColorGlyph(face, glyphId, snappedPx, opaqueInk);
        if (!rendered) return false;
        region = sprites_->get(key, rendered->image);
        if (!region) return false;
        metric = metrics.insert_or_assign(key, SpriteAtlasCache::ColorGlyphMetrics{
            rendered->left, rendered->top, float(rendered->image.width), float(rendered->image.height)
        }).first;
    }
    const auto& color = metric->second;
    const RectF box{float(std::floor(x)) + color.left,
                    std::round(baseline - offsetY / 64.f) - color.top,
                    color.width, color.height};
    p.drawSprite(box, *region, {255, 255, 255, ink.a}, gfx::Bilinear);
    return true;
}

const GlyphAtlasCache::Glyph* GlyphAtlasCache::lookup(std::uint32_t faceId, std::uint16_t id,
                                                      float px, std::uint64_t pxQ, unsigned phase,
                                                      const gfx::FontCollection& collection,
                                                      bool monospace) {
    if (phase >= 4) return nullptr;
    const auto key = packGlyphKey(faceId, id, pxQ, phase, monospace);
    if (const auto* hit = findGlyph(key)) return hit;
    ++rasterizations;
    auto bitmap = collection.face(faceId).rasterize(id, px, phase);
    if (bitmap.width <= 0 || bitmap.height <= 0) {
        return &storeGlyph(key, Glyph{{}, 0, 0, 0.f, 0.f, true});
    }
    auto region = allocateAtlasRegion(static_cast<unsigned>(bitmap.width),
                                      static_cast<unsigned>(bitmap.height));
    if (!region || !atlas.write(*region, bitmap.alpha)) {
        ++allocationFailures;
        return nullptr;
    }
    return &storeGlyph(key, Glyph{*region, bitmap.bearing_x, bitmap.bearing_y,
                                  float(region->rect.width), float(region->rect.height), false});
}

namespace {
gfx::Rgba8 selectGlyphInk(const GlyphSelection& selection, std::size_t clusterByte,
                          gfx::Rgba8 tint, gfx::Rgba8 selected) noexcept {
    return selection.contains(clusterByte) ? selected : tint;
}

bool validGlyphPos(std::uint16_t glyphId, double pos, std::uint64_t& missingGlyphs) noexcept {
    if (glyphId == 0) {
        ++missingGlyphs;
        return false;
    }
    return std::isfinite(pos);
}
} // namespace

void GlyphAtlasCache::draw(Painter& p, const gfx::ShapedRun& run, float x, float baseline, float px,
                           Color color, bool monospace, GlyphSelection selection) {
    syncFontRevision();
    const bool useMonospace = monospace && monospaceFonts_.has_value();
    const auto& collection = useMonospace ? *monospaceFonts_ : fonts;
    const auto tint = UiContext::rgba(color);
    const auto selected = UiContext::rgba(selection.foreground);
    if (!validRasterRequest(px, 0)) {
        countMissingGlyphs(run, missingGlyphs);
        return;
    }
    const auto pxQ = quantizeGlyphPx(px);
    unsigned lastPage = 256;
    double pen = x;
    for (const auto& g : run.glyphs) {
        const double pos = std::round((pen + g.offset_x / 64.0) * 4) / 4;
        pen += g.advance_26_6 / 64.0;
        if (!validGlyphPos(g.glyph_id, pos, missingGlyphs)) continue;
        const auto ink = selectGlyphInk(selection, g.cluster_byte, tint, selected);
        if (drawColor(p, collection.face(g.face_id), g.face_id, g.glyph_id, px, pxQ, pos,
                      baseline, g.offset_y, ink, useMonospace)) {
            continue;
        }
        const auto phase = static_cast<unsigned>((pos - std::floor(pos)) * 4);
        const auto* glyph = lookup(g.face_id, g.glyph_id, px, pxQ, phase, collection, useMonospace);
        if (!glyph || glyph->empty) continue;
        if (lastPage != glyph->region.page) {
            lastPage = glyph->region.page;
            atlas.touchPage(lastPage);
        }
        const RectF b{float(std::floor(pos)) + glyph->left,
                      std::round(baseline - g.offset_y / 64.f) - glyph->top,
                      glyph->width, glyph->height};
        p.drawGlyph(b, glyph->region, ink, gfx::StemDarkening);
    }
}

std::optional<gfx::AtlasRegion> GlyphAtlasCache::mask(std::string key, const gfx::MaskImage& image) {
    auto it = masks_.find(key);
    if (it != masks_.end() && atlas.valid(it->second)) {
        atlas.touchPage(it->second.page);
        return it->second;
    }
    if (!validPixels(image, 1)) return {};
    auto region = allocateAtlasRegion(image.width, image.height);
    if (!region || !atlas.write(*region, image.pixels)) {
        ++allocationFailures;
        return {};
    }
    return masks_[std::move(key)] = *region;
}

std::optional<gfx::AtlasRegion> SpriteAtlasCache::find(const std::string& key) const {
    auto it = entries_.find(key);
    if (it == entries_.end() || !atlas.valid(it->second)) return {};
    atlas.touchPage(it->second.page);
    return it->second;
}

void SpriteAtlasCache::prune() {
    if (!pagesReplaced(atlas, prevPageEpochs_)) return;
    std::erase_if(entries_, [this](const auto& item) { return !atlas.valid(item.second); });
    std::erase_if(colorGlyphs_, [this](const auto& item) { return !entries_.contains(item.first); });
}

std::optional<gfx::AtlasRegion> SpriteAtlasCache::get(std::string key, const gfx::Image& image) {
    if (auto hit = find(key)) return hit;
    if (!validPixels(image, 4)) return {};
    auto data = image.pixels;
    for (size_t i = 0; i < data.size(); i += 4)
        for (size_t k = i; k < i + 3; ++k)
            data[k] = gfx::Rgba8::multiply(data[k], data[i + 3]);
    auto region = atlas.allocate(image.width, image.height);
    prune();
    if (!region || !atlas.write(*region, data)) return {};
    return entries_[std::move(key)] = *region;
}

namespace {
unsigned quantizeStreamingBucket(unsigned dim) noexcept {
    return std::min((dim + 63u) & ~63u, gfx::SkylineAtlas::maxSize - 2u);
}

bool validStreamingDims(unsigned width, unsigned height) noexcept {
    constexpr unsigned limit = gfx::SkylineAtlas::maxSize - 2u;
    return width > 0 && height > 0 && width <= limit && height <= limit;
}

bool validStreamingSpan(unsigned width, unsigned height, std::size_t bytes,
                        std::size_t stride) noexcept {
    if (!validStreamingDims(width, height)) return false;
    const std::size_t rowBytes = std::size_t(width) * 4u;
    const std::size_t step = stride ? stride : rowBytes;
    return step >= rowBytes && bytes >= rowBytes && (bytes - rowBytes) / step >= height - 1u;
}

gfx::AtlasRegion streamingSubRegion(gfx::AtlasRegion slot, unsigned width,
                                    unsigned height) noexcept {
    return {{slot.rect.x, slot.rect.y, std::uint16_t(width), std::uint16_t(height)},
            slot.page, slot.epoch};
}

bool canReuseStreamingSlot(const gfx::SkylineAtlas& atlas, gfx::AtlasRegion slot,
                           std::optional<unsigned> excludePage) noexcept {
    return atlas.valid(slot) && !atlas.pageReadPinned(slot.page) && excludePage != slot.page;
}

std::optional<gfx::AtlasRegion> commitStreamingWrite(
    gfx::SkylineAtlas& atlas, gfx::AtlasRegion slot, unsigned width, unsigned height,
    std::span<const std::uint8_t> premulRgba, std::size_t stride) {
    const auto sub = streamingSubRegion(slot, width, height);
    if (!atlas.write(sub, premulRgba, stride)) return {};
    atlas.touchPage(slot.page);
    return sub;
}
} // namespace

void SpriteAtlasCache::setMaxPages(unsigned maxPages) {
    maxPages_ = std::clamp(maxPages, 4u, 8u);
    atlas.setMaxPages(maxPages_);
}

void SpriteAtlasCache::syncStreamingAtlas() {
    if (streamingIdentity_ != atlas.identity()) {
        streaming_.clear();
        streamingIdentity_ = atlas.identity();
    }
    if (atlas.maxPages() < maxPages_) atlas.setMaxPages(maxPages_);
}

std::optional<gfx::AtlasRegion> SpriteAtlasCache::writeStreamingSlot(
    StreamingEntry& entry, std::uint8_t slotIndex, unsigned width, unsigned height,
    std::span<const std::uint8_t> premulRgba, std::size_t stride) {
    std::optional<unsigned> excludePage;
    if (entry.hasPublished && atlas.valid(entry.published)) excludePage = entry.published.page;
    auto& slot = entry.slots[slotIndex];
    std::optional<gfx::AtlasRegion> written;
    if (canReuseStreamingSlot(atlas, slot, excludePage))
        written = commitStreamingWrite(atlas, slot, width, height, premulRgba, stride);
    if (!written) {
        auto fresh = atlas.allocateStreaming(entry.bucketW, entry.bucketH, excludePage);
        if (fresh) written = commitStreamingWrite(atlas, *fresh, width, height, premulRgba, stride);
        if (written) slot = *fresh;
    }
    if (!written) return {};
    entry.active = slotIndex;
    entry.published = *written;
    entry.hasPublished = true;
    return written;
}

std::optional<gfx::AtlasRegion> SpriteAtlasCache::updateStreaming(
    std::string_view key, unsigned width, unsigned height,
    std::span<const std::uint8_t> premulRgba, std::size_t stride) {
    syncStreamingAtlas();
    if (!validStreamingSpan(width, height, premulRgba.size(), stride)) return {};
    auto it = streaming_.find(key);
    if (it == streaming_.end())
        it = streaming_.emplace(std::string(key), StreamingEntry{}).first;
    auto& entry = it->second;
    const unsigned bw = quantizeStreamingBucket(width);
    const unsigned bh = quantizeStreamingBucket(height);
    if (entry.bucketW != bw || entry.bucketH != bh) {
        entry.slots = {};
        entry.bucketW = bw;
        entry.bucketH = bh;
    }
    const std::uint8_t next = entry.hasPublished ? std::uint8_t(entry.active ^ 1u) : 0u;
    if (auto region = writeStreamingSlot(entry, next, width, height, premulRgba, stride))
        return region;
    if (entry.hasPublished && atlas.valid(entry.published)) {
        atlas.touchPage(entry.published.page);
        return entry.published;
    }
    return {};
}

bool SpriteAtlasCache::pageUsedByStreaming(unsigned page) const noexcept {
    for (const auto& [name, entry] : streaming_) {
        if (entry.hasPublished && entry.published.page == page && atlas.valid(entry.published))
            return true;
        if (entry.slots[0].page == page && atlas.valid(entry.slots[0])) return true;
        if (entry.slots[1].page == page && atlas.valid(entry.slots[1])) return true;
    }
    return false;
}

void SpriteAtlasCache::releaseStreaming(std::string_view key) {
    syncStreamingAtlas();
    const auto it = streaming_.find(key);
    if (it == streaming_.end()) return;
    streaming_.erase(it);
    for (unsigned i = 0; i < atlas.pageCount(); ++i) {
        if (atlas.pageStreaming(i) && !pageUsedByStreaming(i))
            atlas.resetStreamingPageIfUnpinned(i);
    }
}

UiContext::UiContext(gfx::FontFace face, ThemeTokens tokens, EventLoop* loop)
    : UiContext(std::make_shared<TextResources>(std::move(face)), tokens, loop) {}

UiContext::UiContext(std::shared_ptr<TextResources> resources, ThemeTokens tokens, EventLoop* loop)
    : resources_(resources ? std::move(resources) : throw std::invalid_argument("null text resources")),
      theme(tokens), glyphs(resources_->glyphs), sprites(resources_->sprites), loop(loop),
      previousTheme_(tokens) {
}

void UiContext::syncThemeRevisions() {
    // Also detect legacy writes to the public fields at the frame boundary.
    if (!sameTheme(theme, previousTheme_)) {
        previousTheme_ = theme;
        ++tokenRevision_;
    }
    if (style != previousStyle_) {
        previousStyle_ = style;
        ++controlStyleRevision_;
        ++layoutEpoch_;
        invalidateRetained();
    }
}

void UiContext::setTheme(const ThemeTokens& tokens) {
    if (sameTheme(theme, tokens) && sameTheme(previousTheme_, tokens)) return;
    theme = tokens;
    syncThemeRevisions();
    if (window) window->requestFrame();
}

void UiContext::setThemeStyle(const ThemeStyle& next) {
    if (style == next && previousStyle_ == next) return;
    style = next;
    syncThemeRevisions();
    if (window) window->requestFrame();
}

void UiContext::setButtonStyle(ButtonStylePreset preset) {
    auto next = style;
    next.buttonStyle = preset;
    setThemeStyle(next);
}

void UiContext::setInterfaceStyle(InterfaceStyle nextStyle) {
    auto next = style;
    next.interfaceStyle = nextStyle;
    setThemeStyle(next);
}

void UiContext::setUiDensity(UiDensity density) {
    auto next = style;
    next.density = density;
    setThemeStyle(next);
}

UiContext::~UiContext() {
    a11yObservers_.clear();
    primaryA11yKey_ = nullptr;
    primaryA11yObserver_ = {};
    snapshotObservers_.clear();
    if (contextCell_) *contextCell_ = nullptr;
    window = nullptr;
    blurring_ = true;
    cancelDrag();
    animator_.reset();
    animatorLoop_ = nullptr;
    cancelTooltip();
    detachLifetime();
    auto oldFocus = std::exchange(focus_, {});
    oldFocus.invoke([](Widget& w) { w.states.focused = false; });
    auto oldHover = std::exchange(hover_, {});
    oldHover.invoke([](Widget& w) { w.hovered = false; });
    cancelCapture();
    flushDeferred();
    window::detail::wipeString(clipboard_);
}

Animator* UiContext::animator() {
    if (!loop) {
        animator_.reset();
        animatorLoop_ = nullptr;
        return nullptr;
    }
    if (!animator_ || animatorLoop_ != loop) {
        animator_ = std::make_unique<Animator>(*loop);
        animatorLoop_ = loop;
    }
    animator_->reducedMotion = reducedMotion;
    return animator_.get();
}

RectF UiContext::physical(RectF b) const {
    return {b.x * scale, b.y * scale, b.width * scale, b.height * scale};
}

void UiContext::fill(Painter& p, RectF b, Color color, float radius) const {
    if (!isFiniteRect(b) || b.empty()) return;
    p.fillRoundedRect(physical(b), gfx::CornerRadii::uniform(radius * scale), rgba(color));
}

void UiContext::surface(Painter& p, RectF b, Color fill, float radius, Color border,
                        float borderWidth) const {
    if (!isFiniteRect(b) || b.empty()) return;
    p.drawRoundedRect(physical(b), gfx::CornerRadii::uniform(radius * scale), rgba(fill),
                      border.a ? borderWidth * scale : 0.f, rgba(border));
}

void UiContext::gradientFill(Painter& p, RectF b, Color top, Color bottom, float radius) const {
    if (!isFiniteRect(b) || b.empty()) return;
    p.fillVerticalGradient(physical(b), gfx::CornerRadii::uniform(radius * scale), rgba(top), rgba(bottom));
}

void UiContext::shadow(Painter& p, RectF b, float radius, Elevation level) const {
    struct Shadow { float y, sigma, contactY, contactSigma; };
    constexpr std::array levels{
        Shadow{}, Shadow{1, 2, 0.5f, 1}, Shadow{3, 6, 1, 2},
        Shadow{5, 10, 1.5f, 2.5f}, Shadow{12, 22, 3, 5}};
    const auto index = static_cast<std::size_t>(level);
    if (!isFiniteRect(b) || b.empty() || !index || index >= levels.size()) return;
    const auto layer = levels[index];
    const auto corners = gfx::CornerRadii::uniform(radius * scale);
    auto ink = theme.shadow;
    p.drawShadow(physical(b), corners, {0, layer.y * scale}, layer.sigma * scale, rgba(ink));
    ink.a = static_cast<std::uint8_t>(ink.a * 2 / 3);
    p.drawShadow(physical(b), corners, {0, layer.contactY * scale}, layer.contactSigma * scale, rgba(ink));
}

void UiContext::outline(Painter& p, RectF b, Color color, float radius, float width) const {
    if (!isFiniteRect(b) || b.empty()) return;
    p.strokeRoundedRect(physical(b), gfx::CornerRadii::uniform(radius * scale), width * scale, rgba(color));
}

std::uint32_t UiContext::addFallbackFont(gfx::FontFace face) {
    auto id = glyphs.addFallback(std::move(face));
    glyphs.invalidateGlyphMap();
    return id;
}

void UiContext::setMonospaceFont(gfx::FontFace face) {
    glyphs.setMonospaceFont(std::move(face));
}

const gfx::FontCollection& UiContext::fontCollection(bool monospace) const {
    if (monospace) {
        if (const auto* fonts = glyphs.monospaceFonts()) return *fonts;
    }
    return glyphs.fonts;
}

namespace {
float textScale(float scale) noexcept {
    return static_cast<float>(std::max(1., std::round(double(sanitizeScale(scale)) * 1024)) / 1024);
}

float normalizedWrapCacheWidth(float maxWidth) noexcept {
    if (std::isinf(maxWidth) && maxWidth > 0.f) return std::numeric_limits<float>::infinity();
    return (std::isfinite(maxWidth) && maxWidth > 0.f) ? maxWidth : 0.f;
}

bool isAsciiLineBreak(unsigned char ch) noexcept {
    return ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f';
}

bool isUtf8BreakAt(std::string_view text, std::size_t i) noexcept {
    const auto b0 = static_cast<unsigned char>(text[i]);
    if (b0 == 0xc2u && i + 1 < text.size()) {
        const auto b1 = static_cast<unsigned char>(text[i + 1]);
        return b1 == 0x85u || b1 == 0xadu;
    }
    if (b0 == 0xe2u && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80u) {
        const auto b2 = static_cast<unsigned char>(text[i + 2]);
        return b2 == 0xa8u || b2 == 0xa9u;
    }
    return false;
}

bool hasSoftHyphenOrHardBreak(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto ch = static_cast<unsigned char>(text[i]);
        if (isAsciiLineBreak(ch) || (ch >= 0xc2u && isUtf8BreakAt(text, i))) return true;
    }
    return false;
}
} // namespace

TextResources::KeyView UiContext::textKey(std::string_view text, float size, float width,
                                          std::uint16_t weight, bool monospace) const {
    const auto scaleBits = floatBits(textScale(scale));
    // A measurement at another DPI invalidates this context's retained drawing
    // only. Both scales remain available to every user of the shared caches.
    if (retainedFrame_ && scaleBits != floatBits(textScale(retainedFrame_->scale)))
        retainedFrame_->valid = false;
    const auto rev = fontCollection(monospace).revision();
    return {text, language, rev, floatBits(size), floatBits(width),
            scaleBits, baseDirection == LayoutDirection::Rtl ? LayoutDirection::Rtl : LayoutDirection::Ltr,
            weight, monospace};
}

gfx::TextShapeParams shapeParamsFor(LayoutDirection dir) noexcept {
    gfx::TextShapeParams params;
    params.direction = (dir == LayoutDirection::Rtl) ? gfx::BidiDirection::Rtl : gfx::BidiDirection::Auto;
    return params;
}

const gfx::ShapedRun& UiContext::shapeCached(std::string_view s, float size,
                                             std::uint16_t weight) const {
    const auto key = textKey(s, size, 0, weight, false);
    auto& cache = resources_->shapes_;
    if (auto* hit = cache.find(key)) return *hit;
    ++shapeMisses;
    auto clean = sanitizeForFont(s, glyphs.fonts);
    auto run = gfx::TextLayout::shape(clean ? std::string_view(*clean) : s, glyphs.fonts,
                                      size, shapeParamsFor(baseDirection), textScale(scale), weight);
    return cache.insert(TextResources::own(key), std::move(run));
}

const std::string& UiContext::ellipsizeCached(std::string_view s, float size, float maxWidth,
                                              std::uint16_t weight) const {
    const auto key = textKey(s, size, maxWidth, weight, false);
    auto& cache = resources_->ellipses_;
    if (auto* hit = cache.find(key)) return *hit;
    ++ellipsizeMisses;
    auto clean = sanitizeForFont(s, glyphs.fonts);
    auto shortText = gfx::TextLayout::ellipsize(clean ? std::string_view(*clean) : s, glyphs.fonts,
                                                size, maxWidth, shapeParamsFor(baseDirection),
                                                textScale(scale), weight);
    return cache.insert(TextResources::own(key), std::move(shortText));
}

float UiContext::width(std::string_view s, float size, std::uint16_t weight) const {
    return float(shapeCached(s, size, weight).width() / textScale(scale));
}

const gfx::ParagraphLayout& UiContext::wrapCached(std::string_view s, float size, float maxWidth,
                                                  bool monospace, std::uint16_t weight) const {
    const float normW = normalizedWrapCacheWidth(maxWidth);
    const auto key = textKey(s, size, normW, weight, monospace);
    auto& cache = resources_->wraps_;
    if (auto* hit = cache.find(key)) return *hit;
    const float effScale = textScale(scale);
    if (std::isfinite(normW) && normW > 0.f && !hasSoftHyphenOrHardBreak(s)) {
        const auto& flat = wrapCached(s, size, std::numeric_limits<float>::infinity(), monospace, weight);
        if (flat.width + double(size) * effScale <= double(normW) * effScale) return flat;
    }
    const auto& fonts = fontCollection(monospace);
    auto clean = sanitizeForFont(s, fonts);
    const double wrapPx = std::isinf(normW) ? std::numeric_limits<double>::infinity()
                                            : double(normW) * effScale;
    auto layout = gfx::TextLayout::wrap(clean ? std::string_view(*clean) : s, fonts, size,
                                        wrapPx, shapeParamsFor(baseDirection), effScale, weight);
    return cache.insert(TextResources::own(key), std::move(layout));
}

gfx::ParagraphLayout UiContext::wrapText(std::string_view s, float size, float maxWidth,
                                         bool monospace, std::uint16_t weight) const {
    return wrapCached(s, size, maxWidth, monospace, weight);
}

bool UiContext::text(Painter& p, RectF box, std::string_view s, Color color, float size, bool centered,
                     bool ellipsis, std::uint16_t weight) {
    auto b = physical(box);
    if (!isFiniteRect(b) || b.empty()) return !s.empty();
    const auto* run = &shapeCached(s, size, weight);
    bool clipped = run->width() > double(b.width) + 0.5;
    if (clipped && ellipsis) {
        const auto& shortText = ellipsizeCached(s, size, box.width * textScale(scale), weight);
        run = &shapeCached(shortText, size, weight);
    }
    auto m = glyphs.fonts.primary().metrics();
    float px = size * scale;
    const float baseline = detail::centeredBaseline(b, m, px);
    float x = centered ? b.x + (b.width - float(run->width())) * 0.5f : b.x;
    bool needClip = clipped || !textFitsBox(b, *run, m, px);
    drawTextRun(p, glyphs, b, *run, x, baseline, px, color, needClip);
    return clipped;
}

detail::FlexScratchFrame& UiContext::acquireFlexScratch() {
    const std::size_t depth = flexScratchDepth_;
    if (depth >= flexScratch_.size()) {
        flexScratch_.push_back(std::make_unique<detail::FlexScratchFrame>());
    }
    ++flexScratchDepth_;
    auto& frame = *flexScratch_[depth];
    frame.reset();
    return frame;
}

void UiContext::releaseFlexScratch() noexcept {
    if (flexScratchDepth_ > 0) --flexScratchDepth_;
}

bool UiContext::hasInvalidFocus(Widget& root) const {
    auto* active = focused();
    return active && (!canReceiveFocus(active) || !active->within(*root.focusScope()));
}

bool UiContext::hasInvalidPointerState(Widget& root) const {
    auto* scope = root.focusScope();
    auto* cap = captured();
    if (cap && (!cap->interactive() || !cap->within(*scope))) return true;
    auto* hov = hovered();
    return hov && (!hov->interactive() || !hov->within(*scope));
}

bool UiContext::validatePointerState(Widget& root) {
    auto* scope = root.focusScope();
    bool cleared = false;
    if (auto* cap = captured(); cap && (!cap->interactive() || !cap->within(*scope))) {
        cancelCapture();
        cleared = true;
    }
    if (auto* hov = hovered(); hov && (!hov->interactive() || !hov->within(*scope))) {
        hover(nullptr);
        cleared = true;
    }
    return cleared;
}

bool UiContext::matchesRetainedViewport(const Widget& root, float w, float h,
                                        float nextScale) const noexcept {
    const auto& rf = *retainedFrame_;
    if (rf.root != &root || rf.rootParent != root.parent()) return false;
    if (auto* parent = root.parent(); parent &&
        (!sameRect(parent->clippedBounds, rf.rootParentClippedBounds) ||
         parent->resolvedDirection() != rf.parentDirection || parent->interactive() != rf.parentInteractive)) {
        return false;
    }
    return sameFloat(w, rf.width) && sameFloat(h, rf.height) && sameFloat(nextScale, rf.scale);
}

bool UiContext::matchesRetainedContext() const noexcept {
    const auto& rf = *retainedFrame_;
    return rf.matchesText(glyphs, glyphs.glyphResetGeneration_) &&
           rf.language == language && rf.baseDirection == baseDirection &&
           rf.controlStyleRevision == controlStyleRevision_ &&
           rf.maskAtlas.matches(glyphs.atlas, rf.usedMaskPages) &&
           rf.spriteAtlas.matches(sprites.atlas, rf.usedSpritePages);
}

bool UiContext::canCheckRetained(const Widget& root, float w, float h,
                                 float nextScale) const noexcept {
    if (!retainedFrame_ || !retainedFrame_->valid || retainedFrame_->mixed || tooltipReady_) return false;
    return matchesRetainedViewport(root, w, h, nextScale) &&
           classifyRetainedWidget(root).has_value() && matchesRetainedContext();
}

bool UiContext::verifyRetainedNode(const Widget& w, std::size_t idx) const noexcept {
    if (w.contextPtr() != this) return false;
    const auto& snap = retainedFrame_->nodes[idx];
    const auto kind = classifyRetainedWidget(w);
    if (!kind || *kind != snap.kind) return false;
    return matchesIdentity(w, w.structureVersion(), snap) && matchesWidgetFields(w, snap);
}

bool UiContext::verifyRetainedSubtree(const Widget& w, std::size_t& idx) const noexcept {
    if (idx >= retainedFrame_->nodes.size()) return false;
    if (!verifyRetainedNode(w, idx++)) return false;
    for (const auto& child : w.children()) {
        if (!verifyRetainedSubtree(*child, idx)) return false;
    }
    return true;
}

struct UiContext::Capture {
    std::size_t count{}, stringBytes{};
    bool reuse{};

    bool childCanReuse(const Widget& w, const RetainedNode& prev, bool inherit) const noexcept {
        return inherit && reuse && inheritsPaint(w, prev);
    }

    bool record(Widget& w, RetainedNode& node, RetainedKind kind, bool painted,
                bool shared, bool& semanticsChanged) const {
        if (shared && matchesWidgetFields(w, node)) return true;
        semanticsChanged |= !sameSemantics(w, node);
        const auto previousTruncation = node.textTruncated;
        const bool same = shared && sameDrawing(w, node);
        captureCommonFields(w, kind, w.structureVersion(), painted, node);
        if (same) node.textTruncated = previousTruncation;
        return same;
    }

    bool fits(const Widget& w) {
        constexpr std::size_t maxNodes = 8192, maxBytes = 2u * 1024u * 1024u;
        const auto bytes = widgetTextBytes(w);
        if (count >= maxNodes || bytes > maxBytes - stringBytes) return false;
        stringBytes += bytes;
        return true;
    }

    void checkOrder(const Widget& w, const RetainedNode& prev, bool painted, std::uint64_t version) {
        // Draw tags are assigned in paint order, including duplicate and empty IDs.
        // Keep both maps only if the entire sequence of registrations is stable.
        reuse = reuse && matchesIdentity(w, version, prev) && painted == prev.painted &&
                w.semanticId == prev.semanticId;
    }
};

bool UiContext::prepareSubtree(Widget& w, Capture& capture, bool parentPainted, bool inherit) {
    const auto kind = classifyRetainedWidget(w);
    if (!kind || w.contextPtr() != this || !capture.fits(w)) return false;
    const bool painted = isNodePainted(w, parentPainted);
    const auto index = capture.count++;
    auto& rf = *retainedFrame_;
    if (index == rf.nodes.size()) {
        rf.nodes.emplace_back();
        rf.spans.emplace_back();
        capture.reuse = false;
    }
    auto& node = rf.nodes[index];
    capture.checkOrder(w, node, painted, w.structureVersion());
    const bool shared = capture.childCanReuse(w, node, inherit);
    bool unchanged = capture.record(w, node, *kind, painted, shared, rf.semanticDirty);
    for (auto& child : w.children()) {
        const auto childIndex = capture.count;
        if (!prepareSubtree(*child, capture, painted, shared)) return false;
        if (!rf.spans[childIndex].reuse) unchanged = false;
    }
    rf.spans[index].end = capture.count;
    rf.spans[index].reuse = unchanged;
    return true;
}

bool UiContext::prepareRetained(Widget& root, Painter& p, float w, float h, bool allowReuse) {
    if (!allowReuse || isDragging() || tooltipReady_ || !classifyRetainedWidget(root)) return false;
    if (!retainedFrame_) retainedFrame_ = std::make_unique<RetainedFrame>();
    auto& rf = *retainedFrame_;
    Capture capture;
    capture.reuse = canCheckRetained(root, w, h, scale);
    rf.semanticDirty = !capture.reuse;
    if (!prepareSubtree(root, capture, true, true)) return false;
    rf.mixed = false;
    rf.leaves.clear();
    rf.valid = false;
    rf.nodes.resize(capture.count);
    rf.spans.resize(capture.count);
    rf.reuse = capture.reuse && rf.tokenRevision == tokenRevision_;
    rf.next = 0;
    rf.semanticDirty |= !capture.reuse;
    rememberMeasurements(capture.reuse);
    rf.replay.begin(p, rf.drawList, rf.reuse);
    return true;
}

void UiContext::paintRetained(Widget& w, Painter& p) {
    auto& rf = *retainedFrame_;
    const auto index = rf.next++;
    auto& span = rf.spans[index];
    auto& node = rf.nodes[index];
    if (!node.painted) {
        rf.next = span.end;
        return;
    }
    const auto start = rf.replay.position(p);
    if (rf.reuse && span.reuse) {
        rf.replay.append(p, rf.drawList, span.first, span.last);
        retainedPrimBytesCopied += (span.last.prim - span.first.prim) * sizeof(gfx::DrawPrim);
        ++retainedSubtreeHits;
        glyphs.missingGlyphs += span.missing;
        rf.rebase(index, start);
        return;
    }
    const auto before = glyphs.missingGlyphs;
    w.paintContents(p, *this);
    rf.semanticDirty |= node.textTruncated != w.textTruncated;
    node.textTruncated = w.textTruncated;
    span.first = start;
    span.last = rf.replay.position(p);
    span.missing = glyphs.missingGlyphs - before;
}

static std::optional<RetainedKind> leafKind(const Widget& w, const Painter& p) {
    if (!w.children().empty() || !isNodePainted(w, true) || p.vectorSink()) return std::nullopt;
    const auto kind = classifyRetainedWidget(w);
    return kind == RetainedKind::FlexBox ? std::nullopt : kind;
}

bool UiContext::paintMixedLeaf(Widget& w, Painter& p) {
    const auto kind = leafKind(w, p);
    if (!kind) return false;
    RectF clip;
    auto& rf = *retainedFrame_;
    if (!rf.replay.parentClip(p, clip)) return false;
    if (!rf.canRecordLeaf(w)) return false;
    rf.leafBytes += widgetTextBytes(w);
    if (rf.next == rf.leaves.size()) rf.leaves.emplace_back();
    auto& leaf = rf.leaves[rf.next++];
    const auto sid = registerFrameId(w.nodeId(), w.semanticId);
    const auto first = rf.replay.position(p);
    auto& span = leaf.span;
    if (rf.reuse && leaf.matches(w, clip, sid) && matchesRetainedContext()) {
        rf.replay.append(p, rf.drawList, span.first, span.last);
        retainedPrimBytesCopied += (span.last.prim - span.first.prim) * sizeof(gfx::DrawPrim);
        ++retainedSubtreeHits;
        glyphs.missingGlyphs += span.missing;
        w.textTruncated = leaf.node.textTruncated;
        p.setSemanticId(sid);
    } else {
        rf.semanticDirty = true;
        const auto before = glyphs.missingGlyphs;
        w.paintContents(p, *this);
        captureCommonFields(w, *kind, w.structureVersion(), true, leaf.node);
        leaf.node.textTruncated = w.textTruncated;
        leaf.tag = sid;
        leaf.direction = w.resolvedDirection();
        leaf.clip = clip;
        leaf.enabled = w.interactive();
        span.missing = glyphs.missingGlyphs - before;
    }
    span.first = first;
    span.last = rf.replay.position(p);
    return true;
}

// Unknown widgets still get their normal measure, arrange and paint callbacks.
// Only reuse exact built-in leaves after checking their final geometry and tag.
bool UiContext::paintMixed(Widget& root, Painter& p, float w, float h) {
    if (!retainedFrame_) retainedFrame_ = std::make_unique<RetainedFrame>();
    auto& rf = *retainedFrame_;
    rf.reuse = rf.valid && rf.mixed && matchesRetainedViewport(root, w, h, scale) &&
               matchesRetainedContext() && rf.tokenRevision == tokenRevision_;
    rf.valid = false;
    rf.mixed = true;
    rf.semanticDirty = !rf.reuse;
    if (!rf.reuse) clearFrameIds();
    rf.nextId = 0;
    rf.mixedAborted = false;
    const auto revision = tokenRevision_;
    rf.nodes.clear();
    rf.spans.clear();
    rf.next = rf.leafBytes = 0;
    rf.replay.begin(p, rf.drawList, rf.reuse);
    ScopedFlag guard(mixing_);
    root.paintTree(p, *this);
    gfx::detail::DrawReplay::end(p);
    trimMixedIds();
    rf.semanticDirty |= rf.next != rf.leaves.size();
    if (!rf.semanticDirty) rf.semanticDirty = !mixedSemanticsMatch(root);
    rf.leaves.resize(rf.next);
    return !rf.mixedAborted && !rf.leaves.empty() && revision == tokenRevision_;
}

void UiContext::invalidateRetained() noexcept {
    if (!retainedFrame_) return;
    retainedFrame_->valid = false;
    retainedFrame_->reuse = false;
    if (mixing_) {
        // A custom painter can move focus. Keep live references valid until
        // its callback returns, then discard the entire mixed recording.
        retainedFrame_->mixedAborted = true;
        return;
    }
    retainedFrame_->leaves.clear();
    retainedFrame_->root = nullptr;
    retainedFrame_->missingGlyphDelta = 0;
    retainedFrame_->nodes.clear();
    retainedFrame_->spans.clear();
    retainedFrame_->drawList.clear();
}

bool UiContext::canReuseLayout(Widget& root, float w, float h, float nextScale) const {
    if (isDragging() || !canCheckRetained(root, w, h, nextScale)) return false;
    std::size_t idx = 0;
    if (!verifyRetainedSubtree(root, idx) || idx != retainedFrame_->nodes.size()) return false;
    return !hasInvalidFocus(root) && !hasInvalidPointerState(root);
}

bool UiContext::verifyLayoutNode(const Widget& w, std::size_t index) const {
    const auto& prev = retainedFrame_->nodes[index];
    return w.contextPtr() == this && matchesIdentity(w, w.structureVersion(), prev) &&
           classifyRetainedWidget(w) == prev.kind;
}

// Validate the complete topology before promoting any cached result. Public fields
// may have changed without a setter, including on a widget hidden last frame.
bool UiContext::visitLayout(Widget& w, std::size_t& index, bool inherited) {
    auto& rf = *retainedFrame_;
    if (index >= rf.nodes.size()) return false;
    if (!verifyLayoutNode(w, index)) return false;
    const auto& prev = rf.nodes[index];

    auto& span = rf.spans[index++];
    const bool stable = inherited && w.visible == prev.visible && w.layoutDirection == prev.layoutDirection;
    span.layoutClean = stable && matchesGeometryFields(w, prev) && sameIntrinsicSize(w, prev);
    for (auto& child : w.children()) {
        const auto i = index;
        if (!visitLayout(*child, index, stable)) return false;
        span.layoutClean &= rf.spans[i].layoutClean;
    }
    return true;
}

void UiContext::rememberMeasurements(bool sameTopology) {
    auto& rf = *retainedFrame_;
    for (std::size_t i = 0; i < rf.nodes.size(); ++i) {
        auto& span = rf.spans[i];
        const auto& w = *rf.nodes[i].ptr;
        if (w.measureEpoch_ != layoutEpoch_) {
            if (!sameTopology || !span.layoutClean) span.measured = false;
            continue;
        }
        span.measured = true;
        span.width = w.measureW_;
        span.height = w.measureH_;
        span.result = w.measureResult_;
    }
}

void UiContext::promoteLayout() {
    auto& rf = *retainedFrame_;
    for (std::size_t i = 0; i < rf.nodes.size(); ++i) {
        const auto& span = rf.spans[i];
        if (!span.layoutClean || !span.measured) continue;
        auto& w = *rf.nodes[i].ptr;
        ++reusedMeasurements;
        w.measureEpoch_ = layoutEpoch_ + 1;
        w.measureW_ = span.width;
        w.measureH_ = span.height;
        w.measureResult_ = span.result;
        if (rf.nodes[i].kind == RetainedKind::FlexBox)
            static_cast<FlexBox&>(w).reuseArrangeEpoch_ = layoutEpoch_ + 1;
    }
}

bool UiContext::planLayout(Widget& root, float w, float h) {
    if (isDragging() || !canCheckRetained(root, w, h, scale)) return false;
    std::size_t index{};
    if (!visitLayout(root, index, true) || index != retainedFrame_->nodes.size()) return false;
    if (retainedFrame_->spans.front().layoutClean) {
        ++layoutEpoch_;
        return true;
    }
    promoteLayout();
    return false;
}

bool UiContext::reuseArrangement(const Widget& box, RectF rect) const noexcept {
    if (!arranging_ || !sameRect(rect, box.bounds)) return false;
    const auto clip = box.parent() ? rect.intersected(box.parent()->clippedBounds) : rect;
    return sameRect(clip, box.clippedBounds);
}

bool UiContext::semanticUnchanged(const Widget& root) const {
    if (retainedFrame_ && retainedFrame_->valid) return !retainedFrame_->semanticDirty;
    return mixedSemanticsMatch(root);
}

void UiContext::replayRetained(gfx::DrawList& list) {
    ++layoutEpoch_;
    for (const auto& node : retainedFrame_->nodes) {
        if (node.painted) node.ptr->textTruncated = node.textTruncated;
    }
    touchUsedPages(glyphs.atlas, retainedFrame_->usedMaskPages);
    touchUsedPages(sprites.atlas, retainedFrame_->usedSpritePages);
    glyphs.missingGlyphs += retainedFrame_->missingGlyphDelta;
    ++retainedHits;
    syncCursor();
    list = retainedFrame_->drawList;
    retainedPrimBytesCopied += list.prims().size_bytes();
}

void UiContext::captureRetained(Widget& root, const gfx::DrawList& list, float w, float h,
                                float nextScale, std::uint64_t missingGlyphDelta) {
    if (!canCaptureRetained(tooltipReady_, w, h, list.prims().size())) {
        invalidateRetained();
        return;
    }
    auto& rf = *retainedFrame_;
    rf.root = &root;
    rf.rootParent = root.parent();
    if (rf.rootParent) {
        rf.rootParentClippedBounds = rf.rootParent->clippedBounds;
        rf.parentDirection = rf.rootParent->resolvedDirection();
        rf.parentInteractive = rf.rootParent->interactive();
    }
    rf.width = w;
    rf.height = h;
    rf.scale = nextScale;
    rf.tokenRevision = tokenRevision_;
    rf.controlStyleRevision = controlStyleRevision_;
    rf.fontRevision = glyphs.fonts.revision();
    const auto* mono = glyphs.monospaceFonts();
    rf.monoRevision = mono ? mono->revision() : 0;
    rf.glyphResetGeneration = glyphs.glyphResetGeneration_;
    rf.glyphMapGeneration = glyphs.glyphMapGeneration();
    rf.language = language;
    rf.baseDirection = baseDirection;
    rf.missingGlyphDelta = missingGlyphDelta;
    rf.drawList = list;
    rf.capturePages(glyphs.atlas, sprites.atlas);
    retainedPrimBytesCopied += list.prims().size_bytes();
    rf.valid = true;
}

const FrameSemanticId* UiContext::frameSemanticId(std::uint32_t id) const noexcept {
    auto it = frameIds_.find(id);
    return it == frameIds_.end() ? nullptr : &it->second;
}

void UiContext::clearFrameIds() {
    frameIds_.clear();
    frameKeys_.clear();
    nextFrameId_ = 1;
    if (retainedFrame_) retainedFrame_->mixedIds.clear();
}

// Preserve the stable prefix of registrations. Reassign only the suffix on
// reorder, rename or virtual row changes, including colliding draw tags.
void UiContext::trimMixedIds() {
    auto& rf = *retainedFrame_;
    if (rf.nextId == rf.mixedIds.size()) return;
    while (rf.mixedIds.size() > rf.nextId) {
        const auto key = rf.mixedIds.back();
        frameKeys_.erase(frameIds_.at(key).nodeId);
        frameIds_.erase(key);
        rf.mixedIds.pop_back();
    }
    nextFrameId_ = 1;
    rf.semanticDirty = true;
}

void UiContext::checkMixedId(NodeId node, std::string_view name) {
    auto& rf = *retainedFrame_;
    if (rf.nextId == rf.mixedIds.size()) return;
    // A freshly painted leaf registers once before and once inside paintContents.
    if (rf.nextId && frameIds_.at(rf.mixedIds[rf.nextId - 1]).nodeId == node) return;
    const auto& entry = frameIds_.at(rf.mixedIds[rf.nextId]);
    if (entry.nodeId == node && entry.semanticId == name) ++rf.nextId;
    else trimMixedIds();
}

std::uint32_t UiContext::registerFrameId(NodeId node, std::string_view name) {
    if (mixing_) checkMixedId(node, name);
    if (auto it = frameKeys_.find(node); it != frameKeys_.end()) return it->second;
    // Preserve legacy draw tags when available. Only node IDs identify widgets.
    auto key = semanticHash(name);
    if (!key || frameIds_.contains(key)) {
        while (nextFrameId_ && frameIds_.contains(nextFrameId_)) ++nextFrameId_;
        if (!nextFrameId_) throw std::overflow_error("Frame semantic IDs exhausted");
        key = nextFrameId_++;
    }
    frameIds_.emplace(key, FrameSemanticId{node, std::string(name)});
    frameKeys_.emplace(node, key);
    if (mixing_) {
        retainedFrame_->mixedIds.push_back(key);
        ++retainedFrame_->nextId;
    }
    return key;
}

void UiContext::arrangeRoot(Widget& root, float w, float h) {
    ScopedFlag active(arranging_);
    ++layoutPasses;
    ++layoutEpoch_;
    root.bind(contextCell_);
    const auto measureStart = std::chrono::steady_clock::now();
    root.measureCached(w, h);
    root.arrange({0, 0, w, h});
    lastMeasureArrangeUs = elapsedMicroseconds(measureStart);
    auto hash = layoutHash(root, std::bit_cast<std::uint32_t>(scale));
    if (hash != previousLayout_) ++layoutRevision;
    previousLayout_ = hash;
}

bool UiContext::retryPartial(bool recording, std::uint64_t before) const {
    return recording && retainedSubtreeHits != before && !retainedFrame_->mixed;
}

void UiContext::setTransparentRoot(bool enabled) noexcept {
    if (transparentRoot_ == enabled) return;
    transparentRoot_ = enabled;
    invalidateRetained();
    if (window) window->requestFrame();
}

void UiContext::paintRootBackground(Painter& p, RectF bounds) const {
    if (!transparentRoot_) fill(p, bounds, theme.window);
}

bool UiContext::paintRoot(Widget& root, Painter& p, float w, float h, bool cleared) {
    const bool recording = prepareRetained(root, p, w, h, !cleared);
    paintRootBackground(p, root.bounds);
    if (recording) {
        if (!retainedFrame_->reuse) clearFrameIds();
        ScopedFlag guard(retaining_);
        root.paintTree(p, *this);
        gfx::detail::DrawReplay::end(p);
    } else if (!cleared && !isDragging() && !tooltipReady_ && !root.children().empty()) {
        return paintMixed(root, p, w, h);
    } else {
        clearFrameIds();
        root.paintTree(p, *this);
    }
    return recording;
}

void UiContext::RenderFrame(Widget& root, gfx::DrawList& list, float w, float h, float factor) {
    flushDeferred();
    syncTextInputClient();
    syncThemeRevisions();
    w = sanitizeDimension(w);
    h = sanitizeDimension(h);
    const float nextScale = sanitizeScale(factor);
    const auto replayStart = std::chrono::steady_clock::now();
    drag_.validate(root);
    const bool reuseLayout = canReuseLayout(root, w, h, nextScale);
    scale = nextScale;
    lastMeasureArrangeUs = 0.0;
    // A token change invalidates the drawing, but verified geometry is still usable.
    if (reuseLayout && retainedFrame_->tokenRevision == tokenRevision_) {
        replayRetained(list);
        lastPaintTreeUs = elapsedMicroseconds(replayStart);
        syncA11yTree(root, true);
        return;
    }
    if (!reuseLayout && !planLayout(root, w, h)) arrangeRoot(root, w, h);
    const bool focusCleared = hasInvalidFocus(root);
    if (focusCleared) focus(nullptr);
    const bool pointerCleared = validatePointerState(root);
    syncCursor();
    const auto hitsBefore = retainedSubtreeHits;
    const auto allocFailuresBefore = glyphs.allocationFailures;
    const auto missingBefore = glyphs.missingGlyphs;
    const auto evictionsBefore = glyphs.pageEvictions;
    const auto epochsBefore = PaintAtlasEpochs::capture(glyphs.atlas, sprites.atlas);
    list.clear();
    Painter p(list);
    const auto paintStart = std::chrono::steady_clock::now();
    const bool cleared = focusCleared || pointerCleared;
    const bool recording = paintRoot(root, p, w, h, cleared);
    if (isDragging()) drag_.paint(p, w, h);
    else paintTooltip(p, w, h);
    const bool discard = shouldInvalidateRetained(recording, allocFailuresBefore, evictionsBefore,
                                                  epochsBefore, glyphs, sprites);
    if (discard) {
        invalidateRetained();
        // New glyphs can evict a page referenced by a sibling's cached primitives.
        // Discard the partial result and paint once without any cached ranges.
        if (retryPartial(recording, hitsBefore)) {
            retainedSubtreeHits = hitsBefore;
            glyphs.missingGlyphs = missingBefore;
            list.clear();
            Painter retry(list);
            paintRootBackground(retry, root.bounds);
            root.paintTree(retry, *this);
        }
    } else {
        captureRetained(root, list, w, h, nextScale, glyphs.missingGlyphs - missingBefore);
    }
    lastPaintTreeUs = elapsedMicroseconds(paintStart);
    syncA11yTree(root, semanticUnchanged(root));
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
    if (!tooltipReady_ || w <= 0.f || h <= 0.f) return;
    auto* tip = hovered();
    if (!tip || !tip->interactive()) return;
    auto label = tooltipText(*tip);
    if (label.empty()) return;
    float tw = std::min(w, std::ceil(width(label)) + 20.f);
    float ty = tip->bounds.bottom() + 4;
    if (ty + 28 > h && tip->bounds.y >= 32) ty = tip->bounds.y - 32;
    RectF b{std::clamp(tip->bounds.x, 0.f, std::max(0.f, w - tw)), std::clamp(ty, 0.f, std::max(0.f, h - 28)),
            tw, 28};
    p.setSemanticId(registerFrameId(tip->nodeId(), tip->semanticId));
    fill(p, b, theme.tooltip, controlRadius(5));
    outline(p, b, theme.border, controlRadius(5));
    text(p, inset(b, 10, 0), label, theme.onTooltip, 14, false, tw >= w - 1.f);
}

void UiContext::destroyLater(Widget& w) {
    if (!w.parent()) return;
    w.visible = false;
    deferred_.emplace_back(w);
    drag_.remove(w);
    if (focused() && focused()->within(w)) focus(nullptr);
    if (captured() && captured()->within(w)) cancelCapture();
    if (hovered() && hovered()->within(w)) hover(nullptr);
    syncCursor();
}

void UiContext::retireLater(std::unique_ptr<Widget> w) {
    if (!w) return;
    w->visible = false;
    drag_.remove(*w);
    if (focused() && focused()->within(*w)) focus(nullptr);
    if (captured() && captured()->within(*w)) cancelCapture();
    if (hovered() && hovered()->within(*w)) hover(nullptr);
    retired_.push_back(std::move(w));
    syncCursor();
}

void UiContext::flushDeferred() {
    auto pending = std::exchange(deferred_, {});
    for (auto ref : pending)
        ref.invoke([](Widget& w) {
            if (auto parent = w.parent()) parent->take(w);
        });
    auto retired = std::exchange(retired_, {});
    retired.clear();
}

void UiContext::registerTransientOverlay(Widget& stack, Widget& layer) {
    std::erase_if(transientOverlays_, [](const TransientOverlay& entry) {
        return !entry.stack.alive() || !entry.layer.alive();
    });
    transientOverlays_.push_back({WeakRef<Widget>(stack), WeakRef<Widget>(layer)});
}

void UiContext::dismissTransientOverlays(Widget& root) {
    std::erase_if(transientOverlays_, [](const TransientOverlay& entry) {
        return !entry.stack.alive() || !entry.layer.alive();
    });
    const auto snapshot = transientOverlays_;
    for (auto it = snapshot.rbegin(); it != snapshot.rend(); ++it) {
        auto* stackW = observe(it->stack);
        auto* layerW = observe(it->layer);
        if (!stackW || !layerW || !stackW->within(root)) continue;
        auto* stack = dynamic_cast<OverlayStack*>(stackW);
        if (stack && stack->top() == layerW) stack->close(*this);
    }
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

void UiContext::setFocusVisible(bool visible) noexcept {
    if (visible == focusVisible()) return;
    modality_ = visible ? InputModality::Keyboard : InputModality::Pointer;
    invalidateRetained();
    if (window) window->requestFrame();
}

void UiContext::focusInitial(Widget& scope) {
    focus(initialStop(scope), FocusReason::OverlayOpen);
}

void UiContext::focusFromPointer(Widget* hit) {
    setFocusVisible(false);
    if (preservesPointerFocus(hit)) return;
    // Resolve the nearest control before applying its policy, including None.
    auto* target = hit;
    while (target && !target->states.focusable) target = target->parent();
    if (target && target->focusPolicy != FocusPolicy::PointerAndKeyboard) return;
    focus(target, FocusReason::Pointer);
}

void UiContext::focus(Widget* target) {
    focus(target, FocusReason::Programmatic);
}

void UiContext::focus(Widget* target, FocusReason reason) {
    if (target && !canReceiveFocus(target)) return;
    if (reason == FocusReason::Pointer) setFocusVisible(false);
    if (reason == FocusReason::Keyboard || reason == FocusReason::Accessibility) setFocusVisible(true);
    focusReason_ = reason;
    changeFocus(target);
}

void UiContext::changeFocus(Widget* target) {
    if (target == focused()) {
        if (focusTransitioning_) ++focusEpoch_;
        return;
    }
    const auto epoch = ++focusEpoch_;
    auto targetRef = weak(target);
    auto previous = std::exchange(focus_, {});
    {
        ScopedFlag transitioning(focusTransitioning_);
        previous.invoke([](Widget& w) {
            w.states.focused = false;
            w.onFocus(false);
        });
    }
    if (focusEpoch_ != epoch || !canReceiveFocus(observe(targetRef))) {
        syncTextInputClient();
        return;
    }
    focus_ = targetRef;
    syncTextInputClient();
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
    captureButton_.reset();
    auto old = std::exchange(capture_, {});
    old.invoke([](Widget& w) { w.onCancel(); });
    if (old.alive()) syncCursor();
}

void UiContext::setCursorOverride(std::optional<window::CursorShape> shape) {
    if (cursorOverride_ == shape) return;
    cursorOverride_ = shape;
    syncCursor();
}

void UiContext::syncCursor() {
    if (!window) return;
    window::CursorShape shape = window::CursorShape::Default;
    if (cursorOverride_.has_value()) {
        shape = *cursorOverride_;
    } else {
        auto* target = hovered();
        auto* grab = captured();
        if (grab && grab->cursorShape() == window::CursorShape::Grabbing) target = grab;
        shape = target && target->interactive() ? target->cursorShape() : window::CursorShape::Default;
        if (drag_.local()) shape = drag_.cursor();
    }
    if (shape == lastCursor_) return;
    lastCursor_ = shape;
    window->setCursor(shape);
}

bool UiContext::traverse(Widget& scope, bool backwards) {
    setFocusVisible(true);
    auto stops = tabStops(*scope.focusScope());
    if (stops.empty()) return false;
    auto it = std::find(stops.begin(), stops.end(), focused());
    size_t i = it - stops.begin();
    if (backwards)
        i = i ? i - 1 : stops.size() - 1;
    else
        i = it == stops.end() ? 0 : (i + 1) % stops.size();
    focus(stops[i], FocusReason::Keyboard);
    return true;
}

void UiContext::shortcut(Key key, std::uint8_t mods, std::function<void()> action) {
    shortcuts_[{key, mods}] = std::move(action);
}

void UiContext::copy(std::string s) {
    ScopedStringWipe wipeInput{s};
    window::detail::wipeString(clipboard_);
    if (window) window->setClipboardText(s);
    else clipboard_ = s;
}

std::string UiContext::paste() const {
    return window ? window->clipboardText() : clipboard_;
}

bool UiContext::dispatch(Widget& root, const window::InputEvent& event) {
    drag_.validate(root);
    bool used = std::visit([&](const auto& e) { return handle(root, e); }, event);
    syncCursor();
    if (used && window) window->requestFrame();
    return used;
}

bool UiContext::dispatch(Widget& root, const window::PlatformEvent& event) {
    drag_.validate(root);
    bool used = std::visit([&](const auto& e) { return handlePlatform(root, e); }, event);
    syncCursor();
    if (used && window) window->requestFrame();
    return used;
}

bool UiContext::beginDrag(Widget& source, DragPayload payload) {
    return drag_.begin(source, std::move(payload));
}

void UiContext::cancelDrag() {
    drag_.cancel();
}

bool UiContext::handlePlatform(Widget& root, const window::DragEnterEvent& e) {
    return drag_.offer(root, e);
}

bool UiContext::handlePlatform(Widget& root, const window::DragMoveEvent& e) {
    return drag_.offer(root, e);
}

bool UiContext::handlePlatform(Widget&, const window::DragLeaveEvent&) {
    if (drag_.local() || !isDragging()) return false;
    cancelDrag();
    return true;
}

bool UiContext::handlePlatform(Widget& root, const window::DragDropEvent& e) {
    if (drag_.local()) {
        if (e.chosenAction) *e.chosenAction = window::DragAction::None;
        return false;
    }
    return drag_.drop(root, e);
}

bool UiContext::handlePlatform(Widget&, const window::PointerLeaveEvent&) {
    if (drag_.local()) {
        drag_.leave(true);
        return true;
    }
    bool changed = hovered() != nullptr || tooltipReady_ || tooltipTimer_ != 0;
    hover(nullptr);
    cancelTooltip();
    syncCursor();
    return changed;
}

bool UiContext::handlePlatform(Widget&, const window::ThemeChangedEvent& e) {
    if (!followSystemTheme) return false;
    setTheme(e.palette ? themeTokensFromPalette(*e.palette)
                       : themeTokens(e.dark ? Theme::Midnight : Theme::Daylight));
    return true;
}

bool UiContext::handlePlatform(Widget&, const window::WindowStateEvent& e) {
    if (!e.minimized) return false;
    ScopedFlag guard(blurring_);
    bool changed = isDragging() || captured() != nullptr || focused() != nullptr || hovered() != nullptr ||
                   tooltipReady_ || tooltipTimer_ != 0;
    cancelDrag();
    cancelCapture();
    hover(nullptr);
    cancelTooltip();
    focus(nullptr);
    return changed;
}

bool UiContext::handlePlatform(Widget& root, const window::FileDropEvent& e) {
    return bubble(root.hitTest(e.x, e.y), [&](Widget& w) { return w.onFileDrop(e, *this); }) != nullptr;
}

PointerButtonEvent UiContext::normalizeClickEvent(const PointerButtonEvent& e, Widget* hit) {
    PointerButtonEvent ev = e;
    const bool mismatch = lastClickButton_.has_value() && *lastClickButton_ == ev.button &&
                          observe(lastClickTarget_) != hit;
    if (ev.clickCount > 1 && mismatch) ev.clickCount = 1;
    lastClickTarget_ = weak(hit);
    lastClickButton_ = ev.button;
    return ev;
}

bool UiContext::handlePressedButton(Widget& root, const PointerButtonEvent& e) {
    setFocusVisible(false);
    if (captured() && captureButton_.has_value() && *captureButton_ != e.button) return false;
    auto* scopeBefore = root.focusScope();
    auto* hit = root.hitTest(e.x, e.y);
    auto hitRef = weak(hit);
    hover(hit);
    cancelCapture();
    focusFromPointer(observe(hitRef));
    hit = observe(hitRef);
    if (!validPressTarget(hit, scopeBefore, root.focusScope())) {
        if (!hit) lastClickTarget_ = {};
        return false;
    }
    const auto ev = normalizeClickEvent(e, hit);
    auto* used = bubble(hit, [&](Widget& w) { return w.onPointer(ev, *this); });
    if (!used) return false;
    if (drag_.session_) return true;
    if (validTargetInScope(used, *root.focusScope())) {
        capture_ = weak(used);
        captureButton_ = ev.button;
    } else {
        used->onCancel();
    }
    return true;
}

bool UiContext::handleReleasedButton(Widget& root, const PointerButtonEvent& e) {
    if (auto* cap = captured()) {
        if (captureButton_.has_value() && *captureButton_ != e.button) return false;
        capture_ = {};
        captureButton_.reset();
        auto* hit = root.hitTest(e.x, e.y);
        if (hovered() == cap && hit != cap) hover(nullptr);
        return bubble(cap, [&](Widget& w) { return w.onPointer(e, *this); }) != nullptr;
    }
    auto* hit = root.hitTest(e.x, e.y);
    hover(hit);
    return bubble(hit, [&](Widget& w) { return w.onPointer(e, *this); }) != nullptr;
}

bool UiContext::handleDragButton(Widget& root, const PointerButtonEvent& e) {
    if (e.pressed && e.button == MouseButton::Right) cancelDrag();
    else if (!e.pressed && e.button == MouseButton::Left) drag_.release(root, e.x, e.y);
    return true;
}

bool UiContext::handle(Widget& root, const PointerButtonEvent& e) {
    if (drag_.session_) return handleDragButton(root, e);
    cancelTooltip();
    if (auto* cap = captured(); cap && !validTargetInScope(cap, *root.focusScope())) {
        cancelCapture();
    }
    return e.pressed ? handlePressedButton(root, e) : handleReleasedButton(root, e);
}

bool UiContext::handleCapturedMove(Widget& root, Widget& cap, const PointerMoveEvent& e) {
    if (hovered() && hovered() != &cap) hover(nullptr);
    cancelTooltip();
    const bool used = bubble(&cap, [&](Widget& w) { return w.onMove(e, *this); }) != nullptr;
    // Route the threshold-crossing motion even if the pointer is already over another view.
    if (drag_.local()) drag_.move(root, e.x, e.y);
    return used || isDragging();
}

bool UiContext::handle(Widget& root, const PointerMoveEvent& e) {
    // A native leave is not a drag motion or a text selection endpoint.
    if (e.x == -1e9f && e.y == -1e9f) {
        hover(nullptr);
        cancelCapture();
        if (drag_.nativeActive()) drag_.leave(true);
        else cancelDrag();
        return true;
    }
    if (drag_.session_) {
        if (drag_.local()) drag_.move(root, e.x, e.y);
        return true;
    }
    if (auto* cap = captured()) {
        if (validTargetInScope(cap, *root.focusScope())) return handleCapturedMove(root, *cap, e);
        cancelCapture();
    }
    auto* hit = root.hitTest(e.x, e.y);
    bool changed = hit != hovered();
    hover(hit);
    return bubble(hit, [&](Widget& w) { return w.onMove(e, *this); }) || changed;
}

bool UiContext::handle(Widget& root, const ScrollEvent& e) {
    cancelTooltip();
    return bubble(root.hitTest(e.x, e.y), [&](Widget& w) { return w.onScroll(e, *this); });
}

bool UiContext::handle(Widget& root, const KeyEvent& e) {
    cancelTooltip();
    if (!e.pressed) return false;
    if (e.key == Key::Escape && drag_.session_) {
        cancelDrag();
        return true;
    }
    auto* scope = root.focusScope();
    if (isTraversal(e)) {
        if (consumeTab(*this, *scope, e)) return true;
        // A key handler may have dismissed the previous focus scope.
        return traverse(*root.focusScope(), e.mods & window::ModShift);
    }
    const NodeId scopeId = scope->nodeId();
    const auto scopeRef = weak(scope);
    if (dispatchKey(*scope, e) || root.focusScope()->nodeId() != scopeId) return true;
    if (handleOverlayEscape(*this, observe(scopeRef), root, scopeId, e)) return true;
    return dispatchShortcut(root, e);
}

bool UiContext::dispatchShortcut(Widget& root, const KeyEvent& e) {
    auto* scope = root.focusScope();
    if (dispatchAction(root, *scope, e)) return true;
    auto it = shortcuts_.find({e.key, e.mods});
    if (scope != &root || it == shortcuts_.end() || !it->second) return false;
    auto action = it->second;
    action();
    return true;
}

bool UiContext::dispatchKey(Widget& scope, const KeyEvent& e) {
    auto* target = focused();
    const NodeId beforeId = target ? target->nodeId() : 0;
    if (!target || !target->within(scope)) target = &scope;
    const bool handled = bubbleWithin(target, scope, [&](Widget& w) { return w.onKey(e, *this); });
    if (auto* after = focused(); isNavigation(e) && after && after->nodeId() != beforeId) {
        setFocusVisible(true);
        focusReason_ = FocusReason::Keyboard;
    }
    return handled;
}

bool UiContext::handle(Widget& root, const window::TextInputEvent& e) {
    auto* w = focused();
    return w && w->within(*root.focusScope()) && w->interactive() && w->onText(e, *this);
}

bool UiContext::handle(Widget& root, const window::ImePreeditEvent& e) {
    auto* w = focused();
    return w && w->within(*root.focusScope()) && w->interactive() && w->onPreedit(e, *this);
}

bool UiContext::handle(Widget&, const window::CloseEvent&) {
    ScopedFlag guard(blurring_);
    focus(nullptr);
    cancelDrag();
    cancelCapture();
    cancelTooltip();
    return false;
}

bool UiContext::handle(Widget& root, const window::FocusEvent& e) {
    if (e.focused) return false;
    ScopedFlag guard(blurring_);
    if (!drag_.nativeActive()) cancelDrag();
    cancelCapture();
    hover(nullptr);
    cancelTooltip();
    focus(nullptr);
    lastClickTarget_ = {};
    dismissTransientOverlays(root);
    return true;
}
} // namespace nuski::ui
