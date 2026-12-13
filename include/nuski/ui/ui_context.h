#pragma once

#include <nuski/ui/widget.h>
#include <nuski/core/theme.h>
#include <nuski/gfx/text_layout.h>
#include <nuski/window/window.h>
#include <map>
#include <tuple>

namespace nuski::ui {

class IconMask {
public:
    using Provider = std::function<gfx::MaskImage(unsigned)>;
    void set(std::string key, gfx::MaskImage image);
    void setProvider(std::string baseKey, Provider provider);
    explicit operator bool() const { return provider_ || image_; }
    bool draw(Painter&, UiContext&, RectF, Color);

private:
    std::string key_;
    Provider provider_;
    std::optional<gfx::MaskImage> image_;
    unsigned cachedPx_{};
};

class GlyphAtlasCache {
public:
    explicit GlyphAtlasCache(gfx::FontFace face) : font(std::move(face)) {}
    const gfx::FontFace font;
    gfx::SkylineAtlas atlas{gfx::AtlasFormat::R8};
    std::uint64_t missingGlyphs{};
    void draw(Painter&, const gfx::ShapedRun&, float x, float baseline, float px, Color);
    std::optional<gfx::AtlasRegion> mask(std::string key, const gfx::MaskImage&);

private:
    struct Glyph {
        gfx::AtlasRegion region;
        int left, top;
    };
    std::optional<Glyph> lookup(std::uint16_t id, float px, unsigned phase);
    std::map<std::tuple<std::uint16_t, float, unsigned>, Glyph> entries_;
    std::map<std::string, gfx::AtlasRegion> masks_;
};

class SpriteAtlasCache {
public:
    gfx::SkylineAtlas atlas{gfx::AtlasFormat::RGBA8};
    // Keys identify immutable image content.
    std::optional<gfx::AtlasRegion> find(const std::string& key) const;
    std::optional<gfx::AtlasRegion> get(std::string key, const gfx::Image&);

private:
    std::map<std::string, gfx::AtlasRegion> entries_;
};

class UiContext : public WeakAnchor {
public:
    explicit UiContext(gfx::FontFace font, ThemeTokens tokens = themeTokens(), EventLoop* loop = nullptr);
    ~UiContext();
    ThemeTokens theme;
    GlyphAtlasCache glyphs;
    SpriteAtlasCache sprites;
    const gfx::FontFace& font() const { return glyphs.font; }
    EventLoop* loop;
    window::Window* window{};
    window::Presenter* presenter{};
    float scale{1};
    std::uint64_t layoutRevision{};
    std::uint64_t layoutEpoch() const noexcept { return layoutEpoch_; }
    void RenderFrame(Widget& root, gfx::DrawList&, float width, float height, float scale = 1);
    void destroyLater(Widget&);
    void flushDeferred();
    bool dispatch(Widget& root, const window::InputEvent&);
    void focus(Widget*);
    bool traverse(Widget& scope, bool backwards = false);
    Widget* focused() const;
    Widget* hovered() const;
    Widget* captured() const;
    void cancelCapture();
    void shortcut(Key key, std::uint8_t mods, std::function<void()> action);
    void copy(std::string text);
    std::string paste() const;

    RectF physical(RectF) const;
    void fill(Painter&, RectF, Color, float radius = 0) const;
    void outline(Painter&, RectF, Color, float radius = 0, float width = 1) const;
    float width(std::string_view, float size = 14) const;
    bool text(Painter&, RectF, std::string_view, Color, float size = 14, bool centered = false,
              bool ellipsis = true);
    static gfx::Rgba8 rgba(Color c) { return gfx::Rgba8::unpack(c.rgba8()); }

private:
    const gfx::ShapedRun& shapeCached(std::string_view, float size) const;
    void paintTooltip(Painter&, float, float);
    void scheduleTooltip(Widget*);
    void cancelTooltip();
    std::string_view tooltipText(const Widget&) const;
    bool handle(Widget&, const PointerButtonEvent&);
    bool handle(Widget&, const PointerMoveEvent&);
    bool handle(Widget&, const ScrollEvent&);
    bool handle(Widget&, const KeyEvent&);
    bool handle(Widget&, const window::TextInputEvent&);
    bool handle(Widget&, const window::ImePreeditEvent&);
    bool handle(Widget&, const window::FocusEvent&);
    template <class T> bool handle(Widget&, const T&) { return false; }
    void hover(Widget*);
    void syncCursor();
    window::CursorShape lastCursor_{window::CursorShape::Default};
    struct ShapeKey {
        std::string text;
        float size;
    };
    struct ShapeKeyLess {
        using is_transparent = void;
        static std::tuple<std::string_view, float> view(const ShapeKey& k) { return {k.text, k.size}; }
        static std::tuple<std::string_view, float> view(const std::pair<std::string_view, float>& k) { return k; }
        template <class A, class B> bool operator()(const A& a, const B& b) const { return view(a) < view(b); }
    };
    WeakRef<Widget> focus_, hover_, capture_;
    std::vector<WeakRef<Widget>> deferred_;
    std::map<std::pair<Key, std::uint8_t>, std::function<void()>> shortcuts_;
    std::string clipboard_;
    std::uint64_t previousLayout_{}, layoutEpoch_{};
    EventLoop::TimerId tooltipTimer_{};
    bool tooltipReady_{};
    mutable float shapeCacheScale_{0};
    mutable std::map<ShapeKey, gfx::ShapedRun, ShapeKeyLess> shapeCache_;
};
} // namespace nuski::ui
