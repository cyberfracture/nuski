// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/a11y_observer.h>
#include <nuski/ui/animation.h>
#include <nuski/ui/dnd.h>
#include <nuski/ui/theme_style.h>
#include <nuski/ui/widget.h>
#include <nuski/core/theme.h>
#include <nuski/gfx/text_layout.h>
#include <nuski/window/window.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nuski::ui {
class ActionRegistry;

namespace detail {
struct EditorInput;
struct SnapshotPool;
struct VirtualModel {
    struct TreeRow {
        std::uint32_t slot, position, siblings;
    };
    std::uint64_t revision{};
    std::vector<TreeRow> rows;
};

struct FlexCell {
    Widget* item{};
    float length{};
    float depth{};
};
struct FlexLine {
    std::size_t first{};
    std::size_t count{};
    float length{};
    float depth{};
};
struct FlexScratchFrame {
    std::vector<FlexCell> cells;
    std::vector<FlexLine> lines;
    std::vector<std::uint8_t> frozen;
    void reset() noexcept {
        cells.clear();
        lines.clear();
        frozen.clear();
    }
};
struct ScopedFlexScratch {
    UiContext* ctx{};
    FlexScratchFrame local{};
    FlexScratchFrame& frame;
    explicit ScopedFlexScratch(UiContext* c);
    ~ScopedFlexScratch();
    ScopedFlexScratch(const ScopedFlexScratch&) = delete;
    ScopedFlexScratch& operator=(const ScopedFlexScratch&) = delete;
};

template <class Key, class Value, class Hash, class Eq, std::size_t Limit = 2048>
struct TwoGenCache {
    static constexpr size_t limit = Limit;
    std::unordered_map<Key, Value, Hash, Eq> current, previous;
    void rotateIfFull() {
        if (current.size() <= limit / 2) return;
        // Promotions also pass here. Drain the old generation before the swap.
        const unsigned budget = current.size() < limit ? 8u : 32u;
        for (unsigned i = 0; i < budget && !previous.empty(); ++i)
            previous.erase(previous.begin());
        if (current.size() >= limit && previous.empty()) previous.swap(current);
    }
    template <class Lookup>
    Value* find(const Lookup& key) {
        if (auto it = current.find(key); it != current.end()) return &it->second;
        auto it = previous.find(key);
        if (it == previous.end()) return nullptr;
        auto node = previous.extract(it);
        rotateIfFull();
        return &current.insert(std::move(node)).position->second;
    }
    Value& insert(Key key, Value value) {
        rotateIfFull();
        return current.emplace(std::move(key), std::move(value)).first->second;
    }
};
} // namespace detail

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

// Half-open UTF-8 range in the displayed run. Shaped glyphs keep their
// original cluster offsets even when the visual order differs from the text.
struct GlyphSelection {
    std::size_t begin{}, end{};
    Color foreground{};
    bool contains(std::size_t byte) const noexcept { return byte >= begin && byte < end; }
};

class SpriteAtlasCache;

class GlyphAtlasCache {
public:
    explicit GlyphAtlasCache(gfx::FontFace face)
        : font(std::move(face)),
          fonts(font),
          cacheRevision_(fonts.revision()) {}
    GlyphAtlasCache(const GlyphAtlasCache&) = delete;
    GlyphAtlasCache& operator=(const GlyphAtlasCache&) = delete;
    const gfx::FontFace font;
    gfx::FontCollection fonts;
    gfx::SkylineAtlas atlas{gfx::AtlasFormat::R8};
    std::uint64_t missingGlyphs{};
    std::uint64_t rasterizations{};
    std::uint64_t allocationFailures{};
    std::uint64_t pageEvictions{};
    std::uint32_t addFallback(gfx::FontFace face) { return fonts.addFace(std::move(face)); }
    void setMaxPages(unsigned maxPages);
    void setMonospaceFont(gfx::FontFace face);
    const gfx::FontCollection* monospaceFonts() const noexcept {
        return monospaceFonts_ ? &*monospaceFonts_ : nullptr;
    }
    std::uint64_t glyphMapGeneration() const noexcept { return glyphMapGeneration_; }
    void invalidateGlyphMap() const;
    void draw(Painter&, const gfx::ShapedRun&, float x, float baseline, float px, Color,
              bool monospace = false, GlyphSelection selection = {});
    std::optional<gfx::AtlasRegion> mask(std::string key, const gfx::MaskImage&);

private:
    friend class TextResources;
    friend class UiContext;
    void reset();
    void setSpriteAtlasCache(SpriteAtlasCache* sprites) noexcept { sprites_ = sprites; }
    bool drawColor(Painter&, const gfx::FontFace&, std::uint32_t faceId, std::uint16_t glyphId,
                   float px, std::uint64_t pxQ, double x, float baseline, int32_t offsetY,
                   gfx::Rgba8 ink, bool monospace);
    struct Glyph {
        gfx::AtlasRegion region{};
        int left{}, top{};
        float width{}, height{};
        bool empty{};
        bool valid(const gfx::SkylineAtlas& a) const { return empty || a.valid(region); }
    };
    struct GlyphSlot {
        std::uint64_t key{};
        Glyph glyph{};
        bool occupied{};
    };
    void syncFontRevision() const;
    void clearGlyphTable() const noexcept;
    const Glyph* findGlyph(std::uint64_t key) const noexcept;
    void rebuildGlyphTable(std::size_t minCap, bool prune);
    const Glyph& storeGlyph(std::uint64_t key, const Glyph& glyph);
    std::optional<gfx::AtlasRegion> allocateAtlasRegion(unsigned w, unsigned h);
    const Glyph* lookup(std::uint32_t faceId, std::uint16_t id, float px, std::uint64_t pxQ,
                        unsigned phase, const gfx::FontCollection& collection, bool monospace);
    std::optional<gfx::FontCollection> monospaceFonts_;
    SpriteAtlasCache* sprites_{};
    mutable std::uint64_t cacheRevision_{0};
    mutable std::uint64_t glyphMapGeneration_{0};
    mutable std::uint64_t glyphResetGeneration_{0};
    std::uint64_t atlasIdentity_{atlas.identity()};
    mutable std::vector<GlyphSlot> entries_;
    mutable std::size_t entryCount_{0};
    std::vector<std::uint64_t> prevPageEpochs_;
    std::map<std::string, gfx::AtlasRegion> masks_;
};

class SpriteAtlasCache {
public:
    gfx::SkylineAtlas atlas{gfx::AtlasFormat::RGBA8};
    // Keys identify immutable image content.
    std::optional<gfx::AtlasRegion> find(const std::string& key) const;
    std::optional<gfx::AtlasRegion> get(std::string key, const gfx::Image&);
    void setMaxPages(unsigned maxPages);
    std::optional<gfx::AtlasRegion> updateStreaming(
        std::string_view key, unsigned width, unsigned height,
        std::span<const std::uint8_t> premulRgba, std::size_t stride = 0);
    void releaseStreaming(std::string_view key);

private:
    friend class GlyphAtlasCache;
    struct ColorGlyphMetrics {
        int left{}, top{};
        float width{}, height{};
    };
    struct StreamingEntry {
        std::array<gfx::AtlasRegion, 2> slots{};
        gfx::AtlasRegion published{};
        unsigned bucketW{};
        unsigned bucketH{};
        std::uint8_t active{0};
        bool hasPublished{false};
    };
    void prune();
    void syncStreamingAtlas();
    std::optional<gfx::AtlasRegion> writeStreamingSlot(
        StreamingEntry& entry, std::uint8_t slotIndex, unsigned width, unsigned height,
        std::span<const std::uint8_t> premulRgba, std::size_t stride);
    bool pageUsedByStreaming(unsigned page) const noexcept;
    unsigned maxPages_{4};
    std::uint64_t streamingIdentity_{0};
    std::vector<std::uint64_t> prevPageEpochs_;
    std::map<std::string, gfx::AtlasRegion> entries_;
    std::map<std::string, ColorGlyphMetrics> colorGlyphs_;
    std::map<std::string, StreamingEntry, std::less<>> streaming_;
};

// Share the font collection, glyph atlas and bounded caches on the same UI thread.
class TextResources {
public:
    explicit TextResources(gfx::FontFace font) : glyphs(std::move(font)) {
        glyphs.setSpriteAtlasCache(&sprites);
    }
    TextResources(const TextResources&) = delete;
    TextResources& operator=(const TextResources&) = delete;
    GlyphAtlasCache glyphs;

private:
    friend class UiContext;
    SpriteAtlasCache sprites;
    template <class Key, class Value, class Hash, class Eq, std::size_t Limit = 2048>
    using TwoGenCache = detail::TwoGenCache<Key, Value, Hash, Eq, Limit>;
    template<class String> struct Key {
        String text, language;
        std::uint64_t fontRevision;
        std::uint32_t sizeBits, widthBits, scaleBits;
        LayoutDirection baseDirection;
        std::uint16_t weight{400};
        bool monospace{false};
    };
    using TextKey = Key<std::string>;
    using KeyView = Key<std::string_view>;
    struct Hash {
        using is_transparent = void;
        template<class String> std::size_t operator()(const Key<String>& k) const noexcept {
            std::size_t h = std::hash<std::string_view>{}(k.text);
            auto mix = [&](std::size_t v) { h ^= v + 0x9e3779b9u + (h << 6) + (h >> 2); };
            mix(std::hash<std::string_view>{}(k.language));
            mix(std::hash<std::uint64_t>{}(k.fontRevision));
            mix(k.sizeBits);
            mix(k.widthBits);
            mix(k.scaleBits);
            mix(static_cast<unsigned>(k.baseDirection));
            mix(k.weight);
            mix(k.monospace ? 1u : 0u);
            return h;
        }
    };
    struct Equal {
        using is_transparent = void;
        template<class A, class B> bool operator()(const Key<A>& a, const Key<B>& b) const noexcept {
            return a.fontRevision == b.fontRevision && a.sizeBits == b.sizeBits &&
                   a.widthBits == b.widthBits && a.scaleBits == b.scaleBits &&
                   a.baseDirection == b.baseDirection && a.weight == b.weight &&
                   a.monospace == b.monospace && a.language == b.language && a.text == b.text;
        }
    };
    static TextKey own(KeyView k) {
        return {std::string(k.text), std::string(k.language), k.fontRevision,
                k.sizeBits, k.widthBits, k.scaleBits, k.baseDirection, k.weight, k.monospace};
    }
    TwoGenCache<TextKey, gfx::ShapedRun, Hash, Equal> shapes_;
    TwoGenCache<TextKey, std::string, Hash, Equal> ellipses_;
    TwoGenCache<TextKey, gfx::ParagraphLayout, Hash, Equal, 512> wraps_;
};

struct FrameSemanticId {
    NodeId nodeId;
    std::string semanticId;
};

enum class InputModality : std::uint8_t { Pointer, Keyboard };
enum class FocusReason : std::uint8_t {
    Pointer, Keyboard, Programmatic, OverlayOpen, Restore, Accessibility
};
enum class Elevation : std::uint8_t { Flat, Control, Raised, Menu, Dialog };

class UiContext : public WeakAnchor {
    std::shared_ptr<TextResources> resources_;
public:
    explicit UiContext(gfx::FontFace font, ThemeTokens tokens = themeTokens(), EventLoop* loop = nullptr);
    explicit UiContext(std::shared_ptr<TextResources> resources, ThemeTokens tokens = themeTokens(),
                       EventLoop* loop = nullptr);
    ~UiContext();
    std::shared_ptr<TextResources> textResources() const { return resources_; }
    LayoutDirection baseDirection{LayoutDirection::Ltr};
    std::string language;
    std::uint64_t windowGeneration{1};
    ThemeTokens theme;
    ThemeStyle style;
    void setTheme(const ThemeTokens&);
    void setThemeStyle(const ThemeStyle&);
    void setButtonStyle(ButtonStylePreset);
    void setInterfaceStyle(InterfaceStyle);
    void setUiDensity(UiDensity);
    std::uint64_t tokenRevision() const noexcept { return tokenRevision_; }
    std::uint64_t controlStyleRevision() const noexcept { return controlStyleRevision_; }
    GlyphAtlasCache& glyphs;
    SpriteAtlasCache& sprites;
    const gfx::FontFace& font() const {
        return glyphs.fonts.faceCount() > 0 ? glyphs.fonts.face(0) : glyphs.font;
    }
    std::uint32_t addFallbackFont(gfx::FontFace face);
    void setMonospaceFont(gfx::FontFace face);
    std::optional<gfx::FontFace> monospaceFont() const {
        if (const auto* fonts = glyphs.monospaceFonts()) return fonts->primary();
        return std::nullopt;
    }
    const gfx::FontCollection& fontCollection(bool monospace) const;
    EventLoop* loop;
    window::Window* window{};
    window::Presenter* presenter{};
    float scale{1};
    bool followSystemTheme{false};
    bool reducedMotion{false};
    // Opt in per window. The palette and custom drawing primitives remain independent.
    void setCompactDesktop(bool enabled);
    bool compactDesktop() const noexcept { return compactDesktop_; }
    bool compactMetrics() const noexcept { return compactDesktop_ || style.density == UiDensity::Compact; }
    // Preserve nominal geometry for controls that only opt into square corners.
    constexpr float controlRadius(float normal) const noexcept {
        return compactDesktop_ || style.buttonStyle == ButtonStylePreset::Square ? 0.f : normal;
    }
    constexpr float surfaceRadius(float normal) const noexcept {
        const float radius = controlRadius(normal);
        switch (style.buttonStyle) {
        case ButtonStylePreset::Compact: return std::min(radius * 0.5f, 10.f);
        case ButtonStylePreset::ModernFlat: return std::min(radius * (2.f / 3.f), 12.f);
        case ButtonStylePreset::Soft: return std::min(radius * 1.4f, 16.f);
        case ButtonStylePreset::Pill: return std::min(radius * 1.5f, 18.f);
        default: return std::min(radius, 14.f);
        }
    }
    constexpr float itemRadius(float normal = 5.f) const noexcept {
        return surfaceRadius(normal);
    }
    constexpr float fieldRadius(float normal = 5.f, float height = 0.f) const noexcept {
        if (style.buttonStyle == ButtonStylePreset::Pill && height > 0.f && height <= 36.f)
            return controlRadius(height * 0.5f);
        return surfaceRadius(normal);
    }
    constexpr float pillRadius(float height) const noexcept {
        const float half = std::max(0.f, height * 0.5f);
        if (style.buttonStyle == ButtonStylePreset::Compact || style.buttonStyle == ButtonStylePreset::ModernFlat)
            return itemRadius(half);
        return controlRadius(half);
    }
    constexpr float focusRadius(float cornerRadius) const noexcept {
        return itemRadius(cornerRadius);
    }
    float uiFontSize(float normal = 14.f) const noexcept {
        if (compactMetrics() && normal == 14.f) return 12.5f;
        if (style.density == UiDensity::Comfortable) return normal == 14.f ? 15.5f : normal * (15.5f / 14.f);
        return normal;
    }
    enum class Chevron { Down, Up, Right };
    void drawChevron(Painter&, RectF slot, Color, Chevron direction = Chevron::Down);
    Animator* animator();
    std::uint64_t layoutRevision{};
    std::uint64_t retainedHits{};
    // Cumulative counts for complete layouts, partial paint reuse and primitive buffer traffic.
    std::uint64_t layoutPasses{};
    std::uint64_t reusedMeasurements{}, reusedArrangements{}, semanticPasses{};
    std::uint64_t retainedSubtreeHits{};
    std::uint64_t retainedPrimBytesCopied{};
    double lastMeasureArrangeUs{0.0};
    double lastPaintTreeUs{0.0};
    mutable std::uint64_t shapeMisses{};
    mutable std::uint64_t ellipsizeMisses{};
    std::uint64_t layoutEpoch() const noexcept { return layoutEpoch_; }
    // Skip the implicit theme.window fill when compositing over another image.
    // Widgets keep painting normally. Clear the render target to transparent.
    void setTransparentRoot(bool enabled = true) noexcept;
    void RenderFrame(Widget& root, gfx::DrawList&, float width, float height, float scale = 1);
    void destroyLater(Widget&);
    void flushDeferred();
    bool dispatch(Widget& root, const window::InputEvent&);
    bool dispatch(Widget& root, const window::PlatformEvent&);
    bool beginDrag(Widget& source, DragPayload payload);
    bool isDragging() const { return drag_.active(); }
    void cancelDrag();
    void focus(Widget*);
    void focus(Widget*, FocusReason);
    InputModality inputModality() const noexcept { return modality_; }
    FocusReason lastFocusReason() const noexcept { return focusReason_; }
    bool traverse(Widget& scope, bool backwards = false);
    bool focusVisible() const noexcept { return modality_ == InputModality::Keyboard; }
    void setFocusVisible(bool visible) noexcept;
    Widget* focused() const;
    Widget* hovered() const;
    Widget* captured() const;
    void cancelCapture();
    void shortcut(Key key, std::uint8_t mods, std::function<void()> action);
    void copy(std::string text);
    std::string paste() const;
    std::shared_ptr<const SemanticSnapshot> semanticSnapshot() const { return snapshot_; }
    void addSemanticSnapshotObserver(SemanticSnapshotObserver*);
    void removeSemanticSnapshotObserver(SemanticSnapshotObserver*);
    void requestSemanticResync(SemanticSnapshotObserver* observer = nullptr);
    bool dispatchSemanticAction(Widget& root, const SemanticActionRequest&);
    // Valid until the next frame.
    const FrameSemanticId* frameSemanticId(std::uint32_t id) const noexcept;
    void setAccessibilityObserver(AccessibilityObserver* observer);
    void addAccessibilityObserver(AccessibilityObserver* observer);
    void removeAccessibilityObserver(AccessibilityObserver* observer);
    void requestA11yResync(AccessibilityObserver* observer = nullptr);
    AccessibilityObserver* accessibilityObserver() const;
    void announce(std::string_view title, std::string_view detail = {}, bool polite = true);
    void setCursorOverride(std::optional<window::CursorShape> shape);
    std::optional<window::CursorShape> cursorOverride() const noexcept { return cursorOverride_; }

    RectF physical(RectF) const;
    void fill(Painter&, RectF, Color, float radius = 0) const;
    void surface(Painter&, RectF, Color fill, float radius, Color border = {0, 0, 0, 0},
                 float borderWidth = 1.f) const;
    void gradientFill(Painter&, RectF, Color top, Color bottom, float radius = 0.f) const;
    void shadow(Painter&, RectF, float radius, Elevation) const;
    void outline(Painter&, RectF, Color, float radius = 0, float width = 1) const;
    float width(std::string_view, float size = 14, std::uint16_t weight = 400) const;
    // Wraps sanitized display text; byte offsets in the returned ParagraphLayout
    // refer to the sanitized display string rather than raw input bytes.
    gfx::ParagraphLayout wrapText(std::string_view, float size, float maxWidth,
                                  bool monospace = false, std::uint16_t weight = 400) const;
    bool text(Painter&, RectF, std::string_view, Color, float size = 14, bool centered = false,
              bool ellipsis = true, std::uint16_t weight = 400);
    static gfx::Rgba8 rgba(Color c) { return gfx::Rgba8::unpack(c.rgba8()); }

private:
    friend class DragManager;
    friend class TreeView;
    DragManager drag_{*this};
    bool compactDesktop_{};
    IconMask downChevron_, upChevron_, rightChevron_;
    friend struct detail::ScopedFlexScratch;
    struct RetainedFrame;
    detail::FlexScratchFrame& acquireFlexScratch();
    void releaseFlexScratch() noexcept;
    bool hasInvalidFocus(Widget& root) const;
    bool matchesRetainedViewport(const Widget& root, float w, float h, float nextScale) const noexcept;
    bool matchesRetainedContext() const noexcept;
    bool canCheckRetained(const Widget& root, float w, float h, float nextScale) const noexcept;
    bool verifyRetainedNode(const Widget& w, std::size_t idx) const noexcept;
    bool verifyRetainedSubtree(const Widget& w, std::size_t& idx) const noexcept;
    struct Capture;
    bool prepareSubtree(Widget&, Capture&, bool parentPainted, bool inherit);
    bool prepareRetained(Widget&, Painter&, float w, float h, bool allowReuse);
    void paintRetained(Widget&, Painter&);
    bool paintRoot(Widget&, Painter&, float w, float h, bool cleared);
    void paintRootBackground(Painter&, RectF) const;
    bool transparentRoot_{};
    bool retaining_{}, mixing_{}, arranging_{};
    friend class FlexBox;
    bool planLayout(Widget& root, float w, float h);
    bool verifyLayoutNode(const Widget&, std::size_t) const;
    bool visitLayout(Widget&, std::size_t& index, bool inherited);
    void promoteLayout();
    void rememberMeasurements(bool sameTopology);
    bool retryPartial(bool recording, std::uint64_t before) const;
    bool reuseArrangement(const Widget&, RectF box) const noexcept;
    bool paintMixedLeaf(Widget&, Painter&);
    bool paintMixed(Widget&, Painter&, float w, float h);
    void clearFrameIds();
    void trimMixedIds();
    void checkMixedId(NodeId, std::string_view);
    bool mixedSemanticsMatch(const Widget&) const;
    bool semanticUnchanged(const Widget&) const;
    bool canReuseLayout(Widget& root, float w, float h, float nextScale) const;
    void replayRetained(gfx::DrawList& list);
    void arrangeRoot(Widget& root, float w, float h);
    void syncThemeRevisions();
    void captureRetained(Widget& root, const gfx::DrawList& list, float w, float h, float nextScale,
                         std::uint64_t missingGlyphDelta);
    void invalidateRetained() noexcept;
    void pruneA11yObservers();
    friend class Widget;
    friend class OverlayStack;
    void focusInitial(Widget& scope);
    void focusFromPointer(Widget* hit);
    void changeFocus(Widget* target);
    struct TextInputBinding;
    friend struct detail::EditorInput;
    const window::TextInputEdit* nativeInput_{};
    void syncTextInputClient();
    void releaseTextFocus(const Widget& subtree);
    window::Window* textInputWindow_{};
    std::uint64_t textInputEpoch_{};
    NodeId textInputRoot_{};
    bool dispatchKey(Widget& scope, const KeyEvent&);
    friend class ActionRegistry;
    struct ActionScope {
        WeakRef<ActionRegistry> registry;
        WeakRef<Widget> owner;
        NodeId id{};
    };
    void bindRegistry(ActionRegistry&, Widget*);
    bool dispatchAction(Widget& root, Widget& scope, const KeyEvent&);
    bool dispatchShortcut(Widget& root, const KeyEvent&);
    bool matchRegistry(NodeId id, const KeyEvent&);
    std::vector<ActionScope> registries_;
    friend class Breadcrumb;
    std::uint64_t focusEpoch() const noexcept { return focusEpoch_; }
    bool isBlurring() const noexcept { return blurring_; }
    void retireLater(std::unique_ptr<Widget> w);
    void registerTransientOverlay(Widget& stack, Widget& layer);
    void dismissTransientOverlays(Widget& root);
    bool hasInvalidPointerState(Widget& root) const;
    bool validatePointerState(Widget& root);
    bool handlePressedButton(Widget& root, const PointerButtonEvent& e);
    bool handleReleasedButton(Widget& root, const PointerButtonEvent& e);
    PointerButtonEvent normalizeClickEvent(const PointerButtonEvent& e, Widget* hit);
    std::uint32_t registerFrameId(NodeId node, std::string_view name);
    void deliverA11yBatch(const detail::QueuedA11yBatch&);
    void dispatchA11yUpdates(detail::QueuedA11yBatch);
    void syncA11yTree(Widget& root, bool retained = false);
    TextResources::KeyView textKey(std::string_view, float size, float width,
                                   std::uint16_t weight = 400, bool monospace = false) const;
    const gfx::ShapedRun& shapeCached(std::string_view, float size,
                                      std::uint16_t weight = 400) const;
    const std::string& ellipsizeCached(std::string_view, float size, float maxWidth,
                                       std::uint16_t weight = 400) const;
    const gfx::ParagraphLayout& wrapCached(std::string_view, float size, float maxWidth,
                                           bool monospace = false, std::uint16_t weight = 400) const;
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
    bool handle(Widget&, const window::CloseEvent&);
    bool handleDragButton(Widget&, const PointerButtonEvent&);
    bool handleCapturedMove(Widget&, Widget&, const PointerMoveEvent&);
    template <class T> bool handle(Widget&, const T&) { return false; }
    bool handlePlatform(Widget&, const window::PointerLeaveEvent&);
    bool handlePlatform(Widget&, const window::ThemeChangedEvent&);
    bool handlePlatform(Widget&, const window::WindowStateEvent&);
    bool handlePlatform(Widget&, const window::FileDropEvent&);
    bool handlePlatform(Widget&, const window::DragEnterEvent&);
    bool handlePlatform(Widget&, const window::DragMoveEvent&);
    bool handlePlatform(Widget&, const window::DragLeaveEvent&);
    bool handlePlatform(Widget&, const window::DragDropEvent&);
    void hover(Widget*);
    void syncCursor();
    std::shared_ptr<UiContext*> contextCell_{std::make_shared<UiContext*>(this)};
    std::unique_ptr<Animator> animator_;
    EventLoop* animatorLoop_{};
    window::CursorShape lastCursor_{window::CursorShape::Default};
    std::optional<window::CursorShape> cursorOverride_;
    struct TransientOverlay {
        WeakRef<Widget> stack;
        WeakRef<Widget> layer;
    };
    WeakRef<Widget> focus_, hover_, capture_;
    std::optional<window::MouseButton> captureButton_;
    WeakRef<Widget> lastClickTarget_;
    std::optional<window::MouseButton> lastClickButton_;
    std::uint64_t focusEpoch_{0};
    bool focusTransitioning_{false};
    InputModality modality_{InputModality::Pointer};
    FocusReason focusReason_{FocusReason::Programmatic};
    bool blurring_{false};
    std::vector<WeakRef<Widget>> deferred_;
    std::vector<std::unique_ptr<Widget>> retired_;
    std::vector<TransientOverlay> transientOverlays_;
    std::map<std::pair<Key, std::uint8_t>, std::function<void()>> shortcuts_;
    std::string clipboard_;
    std::uint64_t previousLayout_{}, layoutEpoch_{};
    ThemeTokens previousTheme_;
    ThemeStyle previousStyle_;
    std::uint64_t tokenRevision_{}, controlStyleRevision_{};
    EventLoop::TimerId tooltipTimer_{};
    bool tooltipReady_{};
    std::unordered_map<std::uint32_t, FrameSemanticId> frameIds_;
    std::unordered_map<NodeId, std::uint32_t> frameKeys_;
    std::uint32_t nextFrameId_{1};
    std::size_t nextVirtualRow_{std::string::npos};
    std::vector<std::unique_ptr<detail::FlexScratchFrame>> flexScratch_;
    std::size_t flexScratchDepth_{0};
    std::unique_ptr<RetainedFrame> retainedFrame_;
    template<class Observer> struct ObserverEntry {
        const Observer* key{};
        WeakRef<Observer> ref;
        std::uint64_t token{0};
        bool pendingInit{true};
    };
    using A11yObserverEntry = ObserverEntry<AccessibilityObserver>;
    using SnapshotEntry = ObserverEntry<SemanticSnapshotObserver>;
    AccessibilityObserver* primaryA11yKey_{nullptr};
    WeakRef<AccessibilityObserver> primaryA11yObserver_;
    std::uint64_t nextA11yObserverToken_{1};
    std::vector<A11yObserverEntry> a11yObservers_;
    std::vector<SnapshotEntry> snapshotObservers_;
    std::shared_ptr<detail::SnapshotPool> snapshotPool_;
    std::shared_ptr<const SemanticSnapshot> snapshot_;
    std::unordered_map<NodeId, detail::VirtualModel> virtualModels_;
    std::vector<A11yAnnouncement> announcements_;
    bool dispatchingA11y_{};
    std::deque<detail::QueuedA11yBatch> pendingBatches_;
};
} // namespace nuski::ui
