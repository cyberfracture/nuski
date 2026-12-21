// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/audits.h>
#include <nuski/devtools/inspector.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/scroll_area.h>
#include <nuski/ui/virtual_list.h>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::agent;
using namespace nuski::devtools;
using namespace nuski::ui;

#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        if (!(expr)) throw std::runtime_error(std::string(#expr) + " at " + std::to_string(__LINE__)); \
    } while (false)

bool hasViolation(const AuditReport& report, std::string_view audit, std::string_view semanticId) {
    for (const auto& issue : report.violations) {
        if (issue.audit == audit && issue.semanticId == semanticId) return true;
    }
    return false;
}

std::size_t countAudit(const AuditReport& report, std::string_view audit) {
    std::size_t count = 0;
    for (const auto& issue : report.violations) {
        if (issue.audit == audit) ++count;
    }
    return count;
}

void renderFrameAndPixels(Widget& root, UiContext& context, gfx::DrawList& frame,
                          gfx::SoftwareBackend& backend, unsigned w, unsigned h) {
    context.RenderFrame(root, frame, float(w), float(h), 1.f);
    CHECK(backend.resize(w, h, gfx::FramebufferFormat::RGBA8));
    backend.render(frame, context.glyphs.atlas, context.sprites.atlas);
}

class WheelTrapButton : public Button {
public:
    using Button::Button;
    int scrollCount{};
    bool onScroll(const ScrollEvent&, UiContext&) override {
        ++scrollCount;
        return true;
    }
};

struct PassiveState {
    std::uint64_t digest{};
    Widget* focused{};
    Widget* hovered{};
    float scrollOffset{};
    std::uint64_t ctxLayoutRev{};
    std::int64_t bridgeRev{};
    int scrollEvents{};
};

PassiveState captureState(const gfx::SoftwareBackend& backend, const UiContext& ctx,
                          const ScrollArea& scroll, const AgentBridge& bridge,
                          const WheelTrapButton& trap) {
    return {backend.frameDigest(), ctx.focused(),      ctx.hovered(),     scroll.offset(),
            ctx.layoutRevision,    bridge.layoutRevision(), trap.scrollCount};
}

void checkSameState(const PassiveState& a, const PassiveState& b) {
    CHECK(a.digest == b.digest);
    CHECK(a.focused == b.focused);
    CHECK(a.hovered == b.hovered);
    CHECK(a.scrollOffset == b.scrollOffset);
    CHECK(a.ctxLayoutRev == b.ctxLayoutRev);
    CHECK(a.bridgeRev == b.bridgeRev);
    CHECK(a.scrollEvents == b.scrollEvents);
}

void menuBarAudit(gfx::FontFace font) {
    ActionRegistry registry;
    registry.registerAction({"open", "Open", "Ctrl+O", {}, Key::O, window::ModCtrl, true, false, false, {}});
    registry.registerAction({"save", "Save", "Ctrl+S", {}, Key::S, window::ModCtrl, false, false, false, {}});
    registry.registerAction({"wrap", "Word wrap", "Alt+W", {}, Key::W, window::ModAlt, true, true, true, {}});
    for (auto theme : {Theme::Midnight, Theme::Daylight}) {
        UiContext context(font, themeTokens(theme));
        OverlayStack root;
        auto& col = root.emplace<FlexBox>(Direction::Column);
        auto& bar = col.emplace<MenuBar>(&registry);
        bar.addMenu("file", "File", {"open", "save", "", "wrap"});
        gfx::DrawList frame;
        gfx::SoftwareBackend backend;
        context.RenderFrame(root, frame, 480, 260);
        CHECK(bar.openMenu("file", context));
        auto* popup = dynamic_cast<PopupMenu*>(root.top());
        CHECK(popup && !popup->children()[1]->states.enabled);
        popup->addSubmenu("recent", "Recent files", [](PopupMenu& sub) { sub.addItem("doc", "Document"); });
        renderFrameAndPixels(root, context, frame, backend, 480, 260);
        const auto report = auditPassive(frame, *context.semanticSnapshot(), backend.pixels(),
                                         480, 260, &context, {.checkDuplicateSemanticIds = true});
        if (!report.passed) throw std::runtime_error(report.toJson().serialize());
    }
}

void stackedDialogAudit(gfx::FontFace font) {
    for (auto theme : {Theme::Midnight, Theme::Daylight}) {
        UiContext context(font, themeTokens(theme));
        OverlayStack root;
        gfx::DrawList frame;
        gfx::SoftwareBackend backend;
        context.RenderFrame(root, frame, 520, 360);
        root.push(std::make_unique<ModalDialog>("Settings"), context);
        root.push(std::make_unique<ConfirmDialog>("Apply changes", "Save settings?"), context);
        renderFrameAndPixels(root, context, frame, backend, 520, 360);
        CHECK(!root.find("/close"));
        const auto report = auditPassive(frame, *context.semanticSnapshot(), backend.pixels(),
                                         520, 360, &context, {.checkDuplicateSemanticIds = true});
        CHECK(report.passed);
    }
}

void passiveAuditAndF12ZeroMutation(gfx::FontFace font) {
    UiContext context(font);
    Widget root(SemanticRole::Window, "App");
    root.semanticId = "app/root";

    auto& scroll = root.emplace<ScrollArea>();
    scroll.semanticId = "app/scroll";
    auto& col = scroll.emplace<FlexBox>(Direction::Column, 6.f, 8.f);
    col.semanticId = "app/col";
    auto& btnA = col.emplace<WheelTrapButton>("First");
    btnA.semanticId = "app/first";
    auto& btnB = col.emplace<Button>("Second");
    btnB.semanticId = "app/second";
    col.emplace<Widget>().preferred.height = 360.f;

    auto& inspector = root.emplace<DevToolsInspector>();
    inspector.bindShortcut(context);

    AgentBridge bridge(root, context, 480, 260, false);
    gfx::DrawList frame;
    gfx::SoftwareBackend backend;
    renderFrameAndPixels(root, context, frame, backend, 480, 260);

    // Establish non-trivial focus, hover, and scroll state.
    scroll.scrollTo(10.f);
    renderFrameAndPixels(root, context, frame, backend, 480, 260);
    context.focus(&btnB);
    const auto hoverPt = btnA.clippedBounds;
    context.dispatch(root, PointerMoveEvent{hoverPt.x + 8.f, hoverPt.y + 8.f});
    CHECK(bridge.settle());
    renderFrameAndPixels(root, context, frame, backend, 480, 260);
    CHECK(context.focused() == &btnB);
    CHECK(context.hovered() == &btnA);
    CHECK(scroll.offset() == 10.f);

    const auto before = captureState(backend, context, scroll, bridge, btnA);

    // 1. Run auditPassive with UiContext* and without UiContext*.
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);
    const auto repWithCtx = auditPassive(frame, *snapshot, backend.pixels(), 480, 260, &context);
    CHECK(repWithCtx.passed);
    const auto repPixelsOnly = auditPassive(frame, *snapshot, backend.pixels(), 480, 260, nullptr);
    CHECK(repPixelsOnly.passed);
    const auto repBridge = bridge.auditPassive();
    CHECK(repBridge.passed);

    const auto afterPassive = captureState(backend, context, scroll, bridge, btnA);
    checkSameState(before, afterPassive);

    // 2. Toggle F12 DevToolsInspector ON via UiContext shortcut, render HUD, then toggle OFF.
    KeyEvent f12{};
    f12.key = Key::F12;
    f12.pressed = true;
    CHECK(context.dispatch(root, f12));
    CHECK(inspector.isOpen());
    inspector.updateFrame(frame, snapshot, backend.pixels(), 480, 260, &context);
    inspector.recordFrameSample({120.0, 240.0, 180.0, static_cast<std::uint32_t>(frame.prims().size()),
                                 context.retainedHits, 2});
    renderFrameAndPixels(root, context, frame, backend, 480, 260);
    CHECK(backend.frameDigest() != before.digest);

    CHECK(context.dispatch(root, f12));
    CHECK(!inspector.isOpen());
    renderFrameAndPixels(root, context, frame, backend, 480, 260);

    const auto afterToggle = captureState(backend, context, scroll, bridge, btnA);
    checkSameState(before, afterToggle);
}

class ColoredLabel : public Label {
public:
    ColoredLabel(std::string text, Color color) : Label(std::move(text), 14.f), ink(color) {}
    Color ink;
    void paint(Painter& p, UiContext& c) override {
        textTruncated = c.text(p, bounds, accessibleName, ink, fontSize);
    }
};

void hashCollisionIndependentViolations(gfx::FontFace font) {
    CHECK(ui::semanticHash("row/1x3dtlh") == 4132759902u);
    CHECK(ui::semanticHash("row/k7epn5") == 4132759902u);

    UiContext context(font);
    context.theme.window = {255, 255, 255};
    FlexBox root(Direction::Column, 6.f, 8.f);
    root.semanticId = "collision/root";

    auto& first = root.emplace<ColoredLabel>("Row One", Color{230, 230, 230});
    first.semanticId = "row/1x3dtlh";
    auto& second = root.emplace<ColoredLabel>("Row Two", Color{230, 230, 230});
    second.semanticId = "row/k7epn5";

    gfx::DrawList frame;
    gfx::SoftwareBackend backend;
    renderFrameAndPixels(root, context, frame, backend, 260, 90);
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);

    // Active runAudits must report BOTH colliding semanticIds independently.
    const auto active = runAudits(root, context, frame);
    CHECK(!active.passed);
    CHECK(hasViolation(active, "DrawListWcagContrast", "row/1x3dtlh"));
    CHECK(hasViolation(active, "DrawListWcagContrast", "row/k7epn5"));

    // Passive audit with UiContext* must report BOTH independently.
    const auto passiveCtx = auditPassive(frame, *snapshot, backend.pixels(), 260, 90, &context);
    CHECK(!passiveCtx.passed);
    CHECK(hasViolation(passiveCtx, "DrawListWcagContrast", "row/1x3dtlh"));
    CHECK(hasViolation(passiveCtx, "DrawListWcagContrast", "row/k7epn5"));

    // Synthetic collision where BOTH DrawPrims literally carry raw hash 4132759902u and context == nullptr.
    gfx::DrawList rawFrame;
    for (const auto& p : frame.prims()) {
        auto copy = p;
        if (gfx::PrimKind(copy.kind) == gfx::PrimKind::GlyphMask) {
            copy.semantic_id = 4132759902u;
        }
        rawFrame.append(copy);
    }
    const auto passiveNoCtx = auditPassive(rawFrame, *snapshot, backend.pixels(), 260, 90, nullptr);
    CHECK(!passiveNoCtx.passed);
    CHECK(hasViolation(passiveNoCtx, "DrawListWcagContrast", "row/1x3dtlh"));
    CHECK(hasViolation(passiveNoCtx, "DrawListWcagContrast", "row/k7epn5"));
}

void hashCollisionVirtualList(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {230, 230, 230};
    VirtualList list({{"1x3dtlh", "First colliding row", ""}, {"k7epn5", "Second colliding row", ""}});
    list.semanticId = "row";

    gfx::DrawList frame;
    gfx::SoftwareBackend backend;
    renderFrameAndPixels(list, context, frame, backend, 260, 120);
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);

    const auto active = runAudits(list, context, frame);
    CHECK(hasViolation(active, "DrawListWcagContrast", "row/1x3dtlh"));
    CHECK(hasViolation(active, "DrawListWcagContrast", "row/k7epn5"));

    const auto passive = auditPassive(frame, *snapshot, backend.pixels(), 260, 120, &context);
    CHECK(hasViolation(passive, "DrawListWcagContrast", "row/1x3dtlh"));
    CHECK(hasViolation(passive, "DrawListWcagContrast", "row/k7epn5"));
}

class PathMaskCanvasWidget : public Widget {
public:
    PathMaskCanvasWidget() : Widget(SemanticRole::Panel, "Canvas") {}
    std::uint16_t maskFlags{gfx::PrimFlag::PathMask};
    void paint(Painter& p, UiContext& c) override {
        auto region = c.glyphs.mask("vector-path-tile", gfx::MaskImage{8, 8, std::vector<std::uint8_t>(64, 255)});
        if (!region) return;
        // Faint vector shape that would fail text contrast if misclassified as text.
        p.drawGlyph(c.physical({10.f, 10.f, 24.f, 24.f}), *region,
                    UiContext::rgba({242, 242, 242}), maskFlags);
    }
};

void pathMaskExcludedFromTextContrast(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    PathMaskCanvasWidget canvas;
    canvas.semanticId = "canvas/vector";

    gfx::DrawList frame;
    gfx::SoftwareBackend backend;
    renderFrameAndPixels(canvas, context, frame, backend, 120, 60);
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);

    // With PrimFlag::PathMask set, zero text WCAG violations in active & passive audits.
    CHECK(runAudits(canvas, context, frame).passed);
    CHECK(auditPassive(frame, *snapshot, backend.pixels(), 120, 60, &context).passed);
    CHECK(auditPassive(frame, *snapshot, backend.pixels(), 120, 60, nullptr).passed);

    // Without PrimFlag::PathMask (normal icon/glyph mask), it IS caught.
    canvas.maskFlags = 0u;
    renderFrameAndPixels(canvas, context, frame, backend, 120, 60);
    snapshot = context.semanticSnapshot();
    CHECK(hasViolation(runAudits(canvas, context, frame), "DrawListWcagContrast", "canvas/vector"));
    CHECK(hasViolation(auditPassive(frame, *snapshot, backend.pixels(), 120, 60, &context),
                       "DrawListWcagContrast", "canvas/vector"));
    CHECK(hasViolation(auditPassive(frame, *snapshot, backend.pixels(), 120, 60, nullptr),
                       "DrawListWcagContrast", "canvas/vector"));
}

void profilerRingWraparoundAndPercentiles(gfx::FontFace) {
    FrameProfiler profiler;
    CHECK(profiler.empty());
    CHECK(profiler.capacity() == 240);
    CHECK(profiler.summarize().count == 0);

    // Push 300 frames: samples 1..300 -> ring must retain exactly 61..300 (240 frames).
    for (std::uint32_t i = 1; i <= 300; ++i) {
        profiler.push({double(i) * 1.0, double(i) * 2.0, double(i) * 3.0, i * 4, i * 5ull, i % 16});
    }
    CHECK(profiler.size() == 240);
    CHECK(profiler.totalRecorded() == 300);
    CHECK(profiler.at(0).layoutUs == 61.0);
    CHECK(profiler.at(239).layoutUs == 300.0);
    CHECK(profiler.latest().layoutUs == 300.0);
    CHECK(profiler.latest().retainedHits == 1500ull);

    const auto summary = profiler.summarize();
    CHECK(summary.count == 240);
    // Total per sample i is 6 * i for i in [61..300].
    // Linear-interpolated percentiles on 240 sorted elements (index 0..239):
    const double expectedP50 = 6.0 * (61.0 + 0.50 * 239.0);
    const double expectedP95 = 6.0 * (61.0 + 0.95 * 239.0);
    const double expectedP99 = 6.0 * (61.0 + 0.99 * 239.0);
    CHECK(std::abs(summary.p50TotalUs - expectedP50) < 1e-6);
    CHECK(std::abs(summary.p95TotalUs - expectedP95) < 1e-6);
    CHECK(std::abs(summary.p99TotalUs - expectedP99) < 1e-6);
    CHECK(std::abs(summary.maxTotalUs - 1800.0) < 1e-6);
    CHECK(std::abs(summary.avgLayoutUs - 180.5) < 1e-6);
    CHECK(std::abs(summary.avgPaintUs - 361.0) < 1e-6);
    CHECK(std::abs(summary.avgPresentUs - 541.5) < 1e-6);
    CHECK(summary.latestRetainedHits == 1500ull);

    profiler.clear();
    CHECK(profiler.empty());
    CHECK(profiler.totalRecorded() == 0);
}

void devToolsSubtreeExcludedFromSemanticsAndBridge(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {16, 16, 16};

    Widget root(SemanticRole::Window, "Root");
    root.semanticId = "app/root";
    auto& content = root.emplace<FlexBox>(Direction::Column, 8.f, 12.f);
    content.semanticId = "app/content";
    auto& title = content.emplace<Label>("Dashboard");
    title.semanticId = "app/title";
    auto& action = content.emplace<Button>("Save");
    action.semanticId = "app/save";

    auto& inspector = root.emplace<DevToolsInspector>();
    CHECK(inspector.isDevToolsOverlay);
    // Add a child inside DevToolsInspector subtree to verify entire subtree exclusion.
    auto& nested = inspector.emplace<Label>("Internal HUD child");
    nested.semanticId = "devtools/nested";

    KeyEvent f12{};
    f12.key = Key::F12;
    f12.pressed = true;
    CHECK(inspector.handleShortcut(f12));
    CHECK(inspector.isOpen());

    AgentBridge bridge(root, context, 640, 360, false);
    CHECK(bridge.settle());

    // 1. SemanticSnapshot must NOT contain DevToolsInspector or its child subtree.
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);
    CHECK(snapshot->find(inspector.nodeId()) == nullptr);
    CHECK(snapshot->find(nested.nodeId()) == nullptr);
    CHECK(snapshot->find(title.nodeId()) != nullptr);
    CHECK(snapshot->find(action.nodeId()) != nullptr);

    // 2. AgentBridge tree.query must NOT expose DevToolsInspector or its children.
    auto queryResp = bridge.handleRequest(core::JsonValue::Object{
        {"jsonrpc", "2.0"}, {"method", "tree.query"}, {"id", 1}, {"params", core::JsonValue::Object{}}});
    const auto serialized = queryResp.serialize();
    CHECK(serialized.find("devtools/inspector") == std::string::npos);
    CHECK(serialized.find("devtools/nested") == std::string::npos);
    CHECK(serialized.find("app/save") != std::string::npos);

    // 3. Interactive hover/click inspection in DevToolsInspector resolves app nodes cleanly.
    gfx::DrawList frame;
    gfx::SoftwareBackend backend;
    renderFrameAndPixels(root, context, frame, backend, 640, 360);
    inspector.updateFrame(frame, snapshot, backend.pixels(), 640, 360, &context);
    CHECK(inspector.lastAudit().passed);

    const auto btnBox = action.clippedBounds;
    const float cx = btnBox.x + 8.f;
    const float cy = btnBox.y + 8.f;
    CHECK(inspector.hitTestSnapshot(cx, cy) == action.nodeId());
    CHECK(inspector.onMove(PointerMoveEvent{cx, cy}, context));
    CHECK(inspector.hoveredNodeId() == action.nodeId());
    CHECK(inspector.onPointer(PointerButtonEvent{cx, cy, MouseButton::Left, true}, context));
    CHECK(inspector.selectedNodeId() == action.nodeId());

    // 4. Open HUD paints cleanly across all tabs with zero sanitizer errors or contrast leaks.
    inspector.recordFrameSample({100.0, 200.0, 150.0, 42, 3, 1});
    for (auto tab : {InspectorTab::Tree, InspectorTab::Contrast, InspectorTab::Profiler}) {
        inspector.setActiveTab(tab);
        renderFrameAndPixels(root, context, frame, backend, 640, 360);
        CHECK(countAudit(auditPassive(frame, *snapshot, backend.pixels(), 640, 360, &context),
                         "DrawListWcagContrast") == 0);
    }

    // 5. JSON-RPC audit.passive & perf.counters work cleanly.
    auto passiveRpc = bridge.handleRequest(core::JsonValue::Object{
        {"jsonrpc", "2.0"}, {"method", "audit.passive"}, {"id", 2}, {"params", core::JsonValue::Object{}}});
    const auto& passiveRes = passiveRpc.getIf<core::JsonValue::Object>()->at("result");
    CHECK(passiveRes.getIf<core::JsonValue::Object>()->at("passed") == core::JsonValue(true));

    auto perfRpc = bridge.handleRequest(core::JsonValue::Object{
        {"jsonrpc", "2.0"}, {"method", "perf.counters"}, {"id", 3}, {"params", core::JsonValue::Object{}}});
    const auto& perfObj = *perfRpc.getIf<core::JsonValue::Object>()->at("result").getIf<core::JsonValue::Object>();
    CHECK(perfObj.contains("retainedHits"));
    CHECK(perfObj.contains("dirtyTiles"));
    CHECK(perfObj.contains("layoutUs"));
    CHECK(perfObj.contains("paintUs"));
    CHECK(perfObj.contains("presentUs"));
}

void passiveGeometryChecks(gfx::FontFace font) {
    UiContext context(font);
    Widget root(SemanticRole::Window, "Geom");
    root.semanticId = "geom/root";

    auto& smallBtn = root.emplace<Button>("X");
    smallBtn.semanticId = "geom/tiny";
    smallBtn.preferred = {16.f, 16.f};

    auto& box = root.emplace<FlexBox>(Direction::Row);
    box.semanticId = "geom/row";
    auto& clipped = box.emplace<Button>("Wide");
    clipped.semanticId = "geom/clipped";
    clipped.preferred = {120.f, 34.f};
    clipped.flexShrink = 0.f;

    gfx::DrawList frame;
    gfx::SoftwareBackend backend;
    renderFrameAndPixels(root, context, frame, backend, 90, 60);
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);

    const auto report = auditPassive(frame, *snapshot, backend.pixels(), 90, 60, &context);
    CHECK(!report.passed);
    CHECK(hasViolation(report, "SiblingOverlap", "geom/row"));
    CHECK(hasViolation(report, "UnintendedClipping", "geom/clipped"));

    // Separate small-target check with a FlexBox so preferred size is honored.
    FlexBox tinyRow(Direction::Row);
    tinyRow.semanticId = "tiny/root";
    auto& tiny = tinyRow.emplace<ToolButton>("x", "Tiny");
    tiny.semanticId = "tiny/btn";
    tiny.preferred = {20.f, 20.f};
    tiny.flexShrink = 0.f;
    renderFrameAndPixels(tinyRow, context, frame, backend, 100, 40);
    snapshot = context.semanticSnapshot();
    const auto tinyRep = auditPassive(frame, *snapshot, backend.pixels(), 100, 40, &context);
    CHECK(hasViolation(tinyRep, "MinTargetSize", "tiny/btn"));
}

gfx::DrawList extractGlyphOnlyDrawList(const gfx::DrawList& src) {
    gfx::DrawList out;
    for (const auto& prim : src.prims()) {
        if (gfx::PrimKind(prim.kind) == gfx::PrimKind::GlyphMask) out.append(prim);
    }
    return out;
}

void glyphOnlyDrawListPassiveContrast(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {16, 16, 16};

    Label label("Readable");
    label.semanticId = "glyph/only";

    gfx::DrawList fullFrame;
    context.RenderFrame(label, fullFrame, 200.f, 50.f, 1.f);
    const auto glyphOnly = extractGlyphOnlyDrawList(fullFrame);
    CHECK(!glyphOnly.prims().empty());

    gfx::SoftwareBackend backend;
    CHECK(backend.resize(200, 50, gfx::FramebufferFormat::RGBA8));
    backend.render(glyphOnly, context.glyphs.atlas, context.sprites.atlas, {255, 255, 255, 255});
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);

    // High-contrast glyph-only DrawList must pass with UiContext* and without UiContext*.
    CHECK(auditPassive(glyphOnly, *snapshot, backend.pixels(), 200, 50, &context).passed);
    CHECK(auditPassive(glyphOnly, *snapshot, backend.pixels(), 200, 50, nullptr).passed);

    // Transparent theme.window falls back to non-glyph surround pixels from rgbaPixels.
    context.theme.window = {0, 0, 0, 0};
    CHECK(auditPassive(glyphOnly, *snapshot, backend.pixels(), 200, 50, &context).passed);

    // Low-contrast glyph-only DrawList must still be flagged.
    context.theme.window = {255, 255, 255};
    context.theme.text = {230, 230, 230};
    context.RenderFrame(label, fullFrame, 200.f, 50.f, 1.f);
    const auto lowGlyphOnly = extractGlyphOnlyDrawList(fullFrame);
    backend.render(lowGlyphOnly, context.glyphs.atlas, context.sprites.atlas, {255, 255, 255, 255});
    snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);
    const auto lowRep = auditPassive(lowGlyphOnly, *snapshot, backend.pixels(), 200, 50, &context);
    CHECK(!lowRep.passed);
    CHECK(hasViolation(lowRep, "DrawListWcagContrast", "glyph/only"));

    // 22px regular text is below WCAG 24px large-text threshold and requires 4.5:1.
    label.fontSize = 22.f;
    context.theme.text = {135, 135, 135};
    renderFrameAndPixels(label, context, fullFrame, backend, 240, 60);
    snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);
    const auto medRep = auditPassive(fullFrame, *snapshot, backend.pixels(), 240, 60, &context);
    CHECK(hasViolation(medRep, "DrawListWcagContrast", "glyph/only"));
}

core::JsonValue::Object callPerfCounters(AgentBridge& bridge, std::int64_t id) {
    auto resp = bridge.handleRequest(core::JsonValue::Object{
        {"jsonrpc", "2.0"}, {"method", "perf.counters"}, {"id", id}, {"params", core::JsonValue::Object{}}});
    return *resp.getIf<core::JsonValue::Object>()->at("result").getIf<core::JsonValue::Object>();
}

void checkPerfMatchesFrameStats(const core::JsonValue::Object& perfObj, const FrameStats& stats) {
    const auto primCount = *perfObj.at("primCount").getIf<std::int64_t>();
    const auto dirtyTiles = *perfObj.at("dirtyTiles").getIf<std::int64_t>();
    const auto retainedHits = *perfObj.at("retainedHits").getIf<std::int64_t>();
    const auto layoutUs = *perfObj.at("layoutUs").getIf<double>();
    const auto paintUs = *perfObj.at("paintUs").getIf<double>();
    const auto presentUs = *perfObj.at("presentUs").getIf<double>();

    CHECK(primCount > 0);
    CHECK(dirtyTiles > 0);
    CHECK(layoutUs >= 0.0);
    CHECK(paintUs >= 0.0);
    CHECK(presentUs >= 0.0);
    CHECK(primCount == static_cast<std::int64_t>(stats.primCount));
    CHECK(dirtyTiles == static_cast<std::int64_t>(stats.dirtyTiles));
    CHECK(retainedHits == static_cast<std::int64_t>(stats.retainedHits));
    CHECK(layoutUs == stats.layoutUs);
    CHECK(paintUs == stats.paintUs);
    CHECK(presentUs == stats.presentUs);
}

void coherentPerfCountersStats(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column, 6.f, 8.f);
    root.semanticId = "perf/root";
    root.emplace<Label>("Alpha").semanticId = "perf/alpha";

    AgentBridge bridge(root, context, 320, 120, false);

    // Calling perf.counters before frame.settle returns coherent stats from the same rendered frame.
    const auto first = callPerfCounters(bridge, 1);
    checkPerfMatchesFrameStats(first, bridge.frameStats());
    const auto firstPrims = *first.at("primCount").getIf<std::int64_t>();

    // Adding content changes primCount and keeps dirtyTiles/presentUs coherent for the new frame.
    root.emplace<Button>("Beta").semanticId = "perf/beta";
    const auto second = callPerfCounters(bridge, 2);
    checkPerfMatchesFrameStats(second, bridge.frameStats());
    const auto secondPrims = *second.at("primCount").getIf<std::int64_t>();
    CHECK(secondPrims > firstPrims);

    // A non-presenting refresh (tree.query) clears stale present stats instead of mixing frames.
    (void)bridge.handleRequest(core::JsonValue::Object{
        {"jsonrpc", "2.0"}, {"method", "tree.query"}, {"id", 3}, {"params", core::JsonValue::Object{}}});
    CHECK(bridge.frameStats().dirtyTiles == 0);
    CHECK(bridge.frameStats().presentUs == 0.0);

    CHECK(bridge.settle());
    CHECK(bridge.frameStats().dirtyTiles > 0);
    CHECK(static_cast<std::int64_t>(bridge.frameStats().primCount) == secondPrims);
}

void scrollOwnershipMetadataAndJson(gfx::FontFace font) {
    UiContext context(font);
    ScrollArea scroll;
    scroll.semanticId = "scroll/root";
    auto& col = scroll.emplace<FlexBox>(Direction::Column, 4.f, 6.f);
    col.semanticId = "scroll/col";
    auto& trap = col.emplace<WheelTrapButton>("Trap");
    trap.semanticId = "scroll/trap";
    col.emplace<Widget>().preferred.height = 300.f;

    gfx::DrawList frame;
    context.RenderFrame(scroll, frame, 240.f, 120.f, 1.f);
    const auto report = runAudits(scroll, context, frame);
    CHECK(!report.passed);

    bool found = false;
    for (const auto& issue : report.violations) {
        if (issue.audit == "ScrollOwnership" && issue.semanticId == "scroll/trap") {
            CHECK(issue.nodeId == trap.nodeId());
            CHECK(!issue.bounds.empty());
            found = true;
        }
    }
    CHECK(found);

    const auto json = report.toJson();
    const auto& issues = *json.getIf<core::JsonValue::Object>()->at("violations").getIf<core::JsonValue::Array>();
    bool foundJson = false;
    for (const auto& item : issues) {
        const auto& obj = *item.getIf<core::JsonValue::Object>();
        if (*obj.at("audit").getIf<std::string>() != "ScrollOwnership") continue;
        CHECK(*obj.at("nodeId").getIf<std::string>() == std::to_string(trap.nodeId()));
        const auto& b = *obj.at("bounds").getIf<core::JsonValue::Object>();
        CHECK(*b.at("width").getIf<double>() > 0.0);
        CHECK(*b.at("height").getIf<double>() > 0.0);
        foundJson = true;
    }
    CHECK(foundJson);
}

void closedInspectorMeasureAndOpenRunAudits(gfx::FontFace font) {
    // 1. Closed DevToolsInspector measures {0, 0} and never alters parent layout.
    DevToolsInspector standalone;
    CHECK(!standalone.isOpen());
    const auto closedMeasure = standalone.measure(800.f, 600.f);
    CHECK(closedMeasure.width == 0.f && closedMeasure.height == 0.f);

    Widget baseline(SemanticRole::Panel);
    baseline.emplace<Button>("OK");
    Widget withClosedHud(SemanticRole::Panel);
    withClosedHud.emplace<Button>("OK");
    auto& closedHud = withClosedHud.emplace<DevToolsInspector>();
    const auto baseSize = baseline.measure(500.f, 300.f);
    const auto hudSize = withClosedHud.measure(500.f, 300.f);
    CHECK(hudSize.width == baseSize.width && hudSize.height == baseSize.height);

    closedHud.setOpen(true);
    const auto openMeasure = closedHud.measure(800.f, 600.f);
    CHECK(openMeasure.width == 800.f && openMeasure.height == 600.f);

    // 2. runAudits passes cleanly even with an open DevToolsInspector attached.
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {16, 16, 16};

    Widget root(SemanticRole::Window, "App");
    root.semanticId = "open/root";
    auto& scroll = root.emplace<ScrollArea>();
    scroll.semanticId = "open/scroll";
    auto& col = scroll.emplace<FlexBox>(Direction::Column, 6.f, 8.f);
    col.semanticId = "open/col";
    auto& save = col.emplace<Button>("Save");
    save.semanticId = "open/save";
    auto& cancel = col.emplace<Button>("Cancel");
    cancel.semanticId = "open/cancel";
    col.emplace<Widget>().preferred.height = 320.f;

    auto& inspector = root.emplace<DevToolsInspector>();
    inspector.setOpen(true);
    CHECK(inspector.isOpen() && inspector.inspectMode());

    gfx::DrawList frame;
    context.RenderFrame(root, frame, 480.f, 260.f, 1.f);
    const auto report = runAudits(root, context, frame);
    CHECK(report.passed);
    CHECK(report.violations.empty());
    CHECK(inspector.visible && inspector.isOpen());

    // Real app occlusion underneath an open DevToolsInspector is still caught.
    auto& blocker = root.emplace<Widget>();
    blocker.semanticId = "open/blocker";
    context.RenderFrame(root, frame, 480.f, 260.f, 1.f);
    const auto occludedReport = runAudits(root, context, frame);
    CHECK(!occludedReport.passed);
    CHECK(hasViolation(occludedReport, "HitTargetOcclusion", "open/save"));
}

gfx::DrawList buildNonCoveringPlusGlyphs(const gfx::DrawList& src) {
    gfx::DrawList out;
    gfx::Painter painter(out);
    painter.fillRoundedRect({180.f, 40.f, 10.f, 10.f}, {}, gfx::Rgba8{255, 255, 255, 255});
    for (const auto& prim : src.prims()) {
        if (gfx::PrimKind(prim.kind) == gfx::PrimKind::GlyphMask) out.append(prim);
    }
    return out;
}

void runAuditsTransparentClearSemantics(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {16, 16, 16};

    Label label("ClearCheck");
    label.semanticId = "clear/check";

    gfx::DrawList fullFrame;
    context.RenderFrame(label, fullFrame, 200.f, 50.f, 1.f);

    // An earlier non-covering prim leaves glyph pixels on transparent clear (black) in runAudits,
    // regardless of opaque theme.window: dark text fails while white text passes.
    const auto darkOnClear = buildNonCoveringPlusGlyphs(fullFrame);
    const auto darkRep = runAudits(label, context, darkOnClear);
    CHECK(!darkRep.passed);
    CHECK(hasViolation(darkRep, "DrawListWcagContrast", "clear/check"));

    context.theme.text = {255, 255, 255};
    context.RenderFrame(label, fullFrame, 200.f, 50.f, 1.f);
    const auto lightOnClear = buildNonCoveringPlusGlyphs(fullFrame);
    CHECK(runAudits(label, context, lightOnClear).passed);

    // Meanwhile, auditPassive on a glyph-only DrawList with opaque theme.window still passes.
    context.theme.text = {16, 16, 16};
    context.RenderFrame(label, fullFrame, 200.f, 50.f, 1.f);
    const auto glyphOnly = extractGlyphOnlyDrawList(fullFrame);
    gfx::SoftwareBackend backend;
    CHECK(backend.resize(200, 50, gfx::FramebufferFormat::RGBA8));
    backend.render(glyphOnly, context.glyphs.atlas, context.sprites.atlas, {255, 255, 255, 255});
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);
    CHECK(auditPassive(glyphOnly, *snapshot, backend.pixels(), 200, 50, &context).passed);
}

void fullFramebufferGlyphNoSelfCollapse(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {0, 0, 0, 0};

    Widget host(SemanticRole::Panel, "FullGlyph");
    host.semanticId = "glyph/full";
    gfx::DrawList frame;
    context.RenderFrame(host, frame, 16.f, 16.f, 1.f);
    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);

    auto region = context.glyphs.mask("full-fb-mask",
                                      gfx::MaskImage{8, 8, std::vector<std::uint8_t>(64, 255)});
    CHECK(region.has_value());
    gfx::DrawList fullGlyph;
    gfx::Painter painter(fullGlyph);
    painter.setSemanticId(ui::semanticHash("glyph/full"));
    painter.drawGlyph({0.f, 0.f, 16.f, 16.f}, *region, gfx::Rgba8{16, 16, 16, 255}, 0u);

    gfx::SoftwareBackend backend;
    CHECK(backend.resize(16, 16, gfx::FramebufferFormat::RGBA8));
    backend.render(fullGlyph, context.glyphs.atlas, context.sprites.atlas, {255, 255, 255, 255});

    // When a glyph fills the entire framebuffer with no exterior ring pixels, sampleFallbackRing
    // must not sample interior glyph ink against itself.
    CHECK(auditPassive(fullGlyph, *snapshot, backend.pixels(), 16, 16, nullptr).passed);
    CHECK(auditPassive(fullGlyph, *snapshot, backend.pixels(), 16, 16, &context).passed);
}

void shortWindowInspectorKeepsTailRowsReachable(gfx::FontFace font) {
    UiContext context(font);
    Widget root(SemanticRole::Window, "ShortApp");
    root.semanticId = "short/root";
    auto& col = root.emplace<FlexBox>(Direction::Column, 4.f, 4.f);
    col.semanticId = "short/col";
    std::vector<Button*> buttons;
    for (int i = 0; i < 12; ++i) {
        auto& btn = col.emplace<Button>("Item " + std::to_string(i));
        btn.semanticId = "short/item-" + std::to_string(i);
        buttons.push_back(&btn);
    }
    auto& inspector = root.emplace<DevToolsInspector>();
    inspector.setOpen(true);

    // Render in a short window (< 260px tall): tree list viewport height is 200 - 34 - 116 = 50px.
    gfx::DrawList frame;
    context.RenderFrame(root, frame, 480.f, 200.f, 1.f);
    const auto panel = inspector.panelRect();
    CHECK(panel.height == 200.f);

    auto snapshot = context.semanticSnapshot();
    CHECK(snapshot != nullptr);
    inspector.setSnapshot(snapshot);
    const ui::NodeId tailNodeId = buttons.back()->nodeId();
    CHECK(snapshot->nodes.back().id == tailNodeId);

    const float clickX = panel.x + 20.f;
    const float bottomRowY = panel.y + 34.f + 40.f;

    // Scroll to the tail of the semantic tree and verify the last row is selectable.
    CHECK(inspector.onScroll(ScrollEvent{clickX, bottomRowY, 0.f, 1000.f}, context));
    CHECK(inspector.onPointer(PointerButtonEvent{clickX, bottomRowY, MouseButton::Left, true}, context));
    CHECK(inspector.selectedNodeId() == tailNodeId);

    // Refresh the semantic snapshot via RenderFrame paint (first RenderFrame publishes the
    // updated snapshot; second RenderFrame's DevToolsInspector::paint() adopts the new revision).
    const auto initialRev = snapshot->revision;
    buttons.front()->accessibleName = "Item 0 updated";
    context.RenderFrame(root, frame, 480.f, 200.f, 1.f);
    context.RenderFrame(root, frame, 480.f, 200.f, 1.f);
    CHECK(inspector.snapshot() != nullptr && inspector.snapshot()->revision > initialRev);
    inspector.selectNode(kInvalidNodeId);
    CHECK(inspector.onPointer(PointerButtonEvent{clickX, bottomRowY, MouseButton::Left, true}, context));
    CHECK(inspector.selectedNodeId() == tailNodeId);

    // Also verify direct setSnapshot() preserves tail scroll reachability.
    buttons.front()->accessibleName = "Item 0 updated again";
    context.RenderFrame(root, frame, 480.f, 200.f, 1.f);
    inspector.setSnapshot(context.semanticSnapshot());
    inspector.selectNode(kInvalidNodeId);
    CHECK(inspector.onPointer(PointerButtonEvent{clickX, bottomRowY, MouseButton::Left, true}, context));
    CHECK(inspector.selectedNodeId() == tailNodeId);
}

} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT).value();
        for (auto test : {menuBarAudit, stackedDialogAudit, passiveAuditAndF12ZeroMutation, hashCollisionIndependentViolations,
                          hashCollisionVirtualList, pathMaskExcludedFromTextContrast,
                          profilerRingWraparoundAndPercentiles,
                          devToolsSubtreeExcludedFromSemanticsAndBridge, passiveGeometryChecks,
                          glyphOnlyDrawListPassiveContrast, coherentPerfCountersStats,
                          scrollOwnershipMetadataAndJson, closedInspectorMeasureAndOpenRunAudits,
                          runAuditsTransparentClearSemantics, fullFramebufferGlyphNoSelfCollapse,
                          shortWindowInspectorKeepsTailRowsReachable}) {
            test(font);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
