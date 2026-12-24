// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/audits.h>
#include <nuski/core/event_loop.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <source_location>
#include <string>
#include <vector>

using namespace nuski;
using namespace nuski::ui;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
}

using FontBytes = std::vector<uint8_t>;
using FontTable = std::pair<std::string_view, FontBytes>;

void putU16(FontBytes& out, uint16_t v) {
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

void putU32(FontBytes& out, uint32_t v) {
    out.push_back(uint8_t(v >> 24));
    out.push_back(uint8_t(v >> 16));
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

void setU16(FontBytes& out, size_t at, uint16_t v) {
    out[at] = uint8_t(v >> 8);
    out[at + 1] = uint8_t(v);
}

void setU32(FontBytes& out, size_t at, uint32_t v) {
    out[at] = uint8_t(v >> 24);
    out[at + 1] = uint8_t(v >> 16);
    out[at + 2] = uint8_t(v >> 8);
    out[at + 3] = uint8_t(v);
}

FontBytes packSfnt(std::vector<FontTable> tables) {
    std::sort(tables.begin(), tables.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    FontBytes out;
    putU32(out, 0x00010000u);
    putU16(out, uint16_t(tables.size()));
    for (int i = 0; i < 3; ++i) putU16(out, 0);
    size_t dir = out.size();
    out.resize(dir + tables.size() * 16, 0);
    for (size_t i = 0; i < tables.size(); ++i) {
        size_t rec = dir + i * 16;
        for (size_t j = 0; j < 4; ++j) out[rec + j] = uint8_t(tables[i].first[j]);
        setU32(out, rec + 8, uint32_t(out.size()));
        setU32(out, rec + 12, uint32_t(tables[i].second.size()));
        out.insert(out.end(), tables[i].second.begin(), tables[i].second.end());
        while (out.size() % 4) out.push_back(0);
    }
    return out;
}

FontBytes makeCmap12(std::span<const char32_t> codepoints) {
    FontBytes out;
    for (uint16_t w : {uint16_t(0), uint16_t(1), uint16_t(3), uint16_t(10)}) putU16(out, w);
    putU32(out, 12);
    putU16(out, 12);
    putU16(out, 0);
    putU32(out, uint32_t(16 + codepoints.size() * 12));
    putU32(out, 0);
    putU32(out, uint32_t(codepoints.size()));
    for (char32_t cp : codepoints) {
        putU32(out, uint32_t(cp));
        putU32(out, uint32_t(cp));
        putU32(out, 1);
    }
    return out;
}

FontBytes makeSimpleGlyf() {
    FontBytes glyf;
    for (int w : {1, 0, 0, 500, 500, 3, 0}) putU16(glyf, uint16_t(w));
    glyf.insert(glyf.end(), {0x31, 0x21, 0x11, 0x21});
    for (int w : {500, -500, 500}) putU16(glyf, uint16_t(w));
    return glyf;
}

gfx::FontFace makeSynthFace(std::vector<char32_t> codepoints, uint16_t advance) {
    FontBytes head(54, 0), hhea(36, 0), maxp, hmtx, loca;
    setU32(head, 12, 0x5f0f3cf5u);
    setU16(head, 18, 1000);
    setU16(hhea, 4, 800);
    setU16(hhea, 6, uint16_t(-200));
    setU16(hhea, 34, 2);
    putU32(maxp, 0x00010000u);
    putU16(maxp, 2);
    for (uint16_t w : {uint16_t(600), uint16_t(0), advance, uint16_t(0)}) putU16(hmtx, w);
    auto glyf = makeSimpleGlyf();
    for (uint16_t w : {uint16_t(0), uint16_t(0), uint16_t(glyf.size() / 2)}) putU16(loca, w);
    std::vector<FontTable> tables{
        {"head", head}, {"hhea", hhea}, {"maxp", maxp}, {"hmtx", hmtx},
        {"cmap", makeCmap12(codepoints)}, {"loca", loca}, {"glyf", glyf},
    };
    auto loaded = gfx::FontFace::load(packSfnt(tables));
    check(loaded.has_value());
    return std::move(*loaded);
}

gfx::Image makeCheckerImage(unsigned w, unsigned h) {
    gfx::Image img{w, h, std::vector<std::uint8_t>(size_t(w) * h * 4, 255)};
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            size_t idx = (size_t(y) * w + x) * 4;
            bool dark = ((x + y) & 1u) == 0;
            img.pixels[idx + 0] = dark ? 40 : 210;
            img.pixels[idx + 1] = dark ? 90 : 220;
            img.pixels[idx + 2] = dark ? 180 : 240;
            img.pixels[idx + 3] = 255;
        }
    }
    return img;
}

struct Scene {
    HeadlessEventLoop loop;
    gfx::DrawList list;
    UiContext c;
    OverlayStack root;

    explicit Scene(gfx::FontFace face, Theme theme = Theme::Daylight)
        : c(std::move(face), themeTokens(theme), &loop) {
        root.role = SemanticRole::Window;
        root.semanticId = "root";
    }

    void frame(float w = 640, float h = 420, float scale = 1.f) { c.RenderFrame(root, list, w, h, scale); }
    bool send(const window::InputEvent& e) { return c.dispatch(root, e); }
    bool sendPlatform(const window::PlatformEvent& e) { return c.dispatch(root, e); }

    void key(Key k, uint8_t mods = 0) {
        KeyEvent e;
        e.key = k;
        e.mods = mods;
        e.pressed = true;
        check(send(e));
    }

    void click(float x, float y) {
        send(PointerButtonEvent{x, y, MouseButton::Left, true});
        send(PointerButtonEvent{x, y, MouseButton::Left, false});
    }

    void click(const Widget& w) {
        auto b = w.bounds;
        click(b.x + b.width * 0.5f, b.y + b.height * 0.5f);
    }

    void advance(int ms) {
        loop.advance(Clock::Time(ms));
        while (loop.runOnce()) {}
    }
};

std::vector<gfx::DrawPrim> semanticPrims(const Scene& s, const Widget& w) {
    std::vector<gfx::DrawPrim> result;
    const auto id = semanticHash(w.semanticId);
    for (const auto& prim : s.list.prims())
        if (prim.semantic_id == id) result.push_back(prim);
    return result;
}

bool near(float a, float b, float tolerance = 0.35f) {
    return std::abs(a - b) <= tolerance;
}

bool isCenteredIconPrim(const gfx::DrawPrim& p, float cx, float cy) {
    return p.kind == std::uint8_t(gfx::PrimKind::GlyphMask) &&
           near(p.x1 - p.x0, 15.f) && near(p.y1 - p.y0, 15.f) &&
           near((p.x0 + p.x1) * 0.5f, cx, 0.55f) && near((p.y0 + p.y1) * 0.5f, cy, 0.55f);
}

bool isSelectedDocumentSurface(const gfx::DrawPrim& p, const Scene& s, float bottom) {
    return p.fill_rgba == s.c.theme.surface.rgba8() && near(p.y1, bottom) &&
           p.p0 > 0.f && p.p1 > 0.f && p.p2 == 0.f && p.p3 == 0.f;
}

bool isDocumentSeparator(const gfx::DrawPrim& p, const Scene& s, float height) {
    return p.fill_rgba == s.c.theme.divider.rgba8() && near(p.x1 - p.x0, 1.f) &&
           near(p.y1 - p.y0, height);
}

bool isCloseBadgePrim(const gfx::DrawPrim& p, float right, float cy) {
    return near(p.x1 - p.x0, 14.f) && near(p.y1 - p.y0, 14.f) && near(p.p0, 2.5f) &&
           near(p.x0, right - 19.f) && near(p.y0, cy - 7.f);
}

void verifyHomeDocumentTab(const Scene& s, const Button& home) {
    const auto homePrims = semanticPrims(s, home);
    const float cx = home.bounds.x + home.bounds.width * 0.5f;
    const float cy = home.bounds.y + home.bounds.height * 0.5f;
    check(std::ranges::any_of(homePrims, [&](const auto& p) { return isCenteredIconPrim(p, cx, cy); }));
    check(std::ranges::any_of(homePrims, [&](const auto& p) {
        return isSelectedDocumentSurface(p, s, home.bounds.bottom());
    }));
    check(std::ranges::any_of(homePrims, [&](const auto& p) {
        return p.aux_rgba == s.c.theme.border.rgba8() && p.param_8_8 == 256 &&
               near(p.y0, home.bounds.y) && p.y1 > home.bounds.bottom();
    }));
    check(std::ranges::none_of(homePrims, [&](const auto& p) {
        return p.fill_rgba == s.c.theme.accent.rgba8() && near(p.y1 - p.y0, 2.f);
    }));
    check(std::ranges::any_of(homePrims, [&](const auto& p) {
        return isDocumentSeparator(p, s, home.bounds.height);
    }));
}

void testDocumentTabBar(gfx::FontFace face) {
    Scene s(face);
    auto& tabs = s.root.emplace<TabBar>();
    tabs.style = TabStyle::Document;
    TabOptions homeOptions;
    homeOptions.pinned = true;
    homeOptions.iconOnly = true;
    homeOptions.tooltip = "Home";
    auto& home = tabs.addTab("home", "Home", homeOptions);
    home.setMask("test/home", gfx::MaskImage{15, 15, std::vector<std::uint8_t>(225, 255)});
    TabOptions closable;
    closable.closable = true;
    auto& general = tabs.addTab("general", "General", closable);
    auto& network = tabs.addTab("network", "Network");
    s.frame(420, 80);

    check(home.bounds.width == 34.f && home.tooltip == "Home");
    check(general.bounds.x == home.bounds.right() && network.bounds.x == general.bounds.right());
    check(!tabs.removeTab("home") && tabs.tabCount() == 3);
    verifyHomeDocumentTab(s, home);
    const float cy = home.bounds.y + home.bounds.height * 0.5f;
    const auto generalPrims = semanticPrims(s, general);
    check(std::ranges::any_of(generalPrims, [&](const auto& p) {
        return isCloseBadgePrim(p, general.bounds.right(), cy);
    }));
    check(std::ranges::any_of(generalPrims, [&](const auto& p) {
        return isDocumentSeparator(p, s, general.bounds.height - 16.f);
    }));

    tabs.selectKey("network");
    s.frame(420, 80);
    for (const auto& prim : semanticPrims(s, general))
        check(!isDocumentSeparator(prim, s, general.bounds.height - 16.f));
}

void testSlider(gfx::FontFace face) {
    Scene s(face);
    auto& slider = s.root.emplace<Slider>(0.f, 100.f, 25.f, 5.f);
    slider.semanticId = "vol/slider";
    slider.accessibleName = "Volume";
    std::vector<float> events;
    auto conn = slider.valueChanged.connect([&](float v) { events.push_back(v); });
    s.frame(240, 60);
    check(slider.role == SemanticRole::Slider);
    check(slider.states.focusable);
    check(slider.bounds.height >= 24.f);
    check(slider.value() == 25.f);
    check(static_cast<Widget&>(slider).value == "25");

    s.c.focus(&slider);
    s.key(Key::Right);
    check(slider.value() == 30.f);
    s.key(Key::Up);
    check(slider.value() == 35.f);
    s.key(Key::Left);
    check(slider.value() == 30.f);
    s.key(Key::Down);
    check(slider.value() == 25.f);
    s.key(Key::PageUp);
    check(slider.value() > 25.f);
    s.key(Key::PageDown);
    check(slider.value() == 25.f);
    s.key(Key::End);
    check(slider.value() == 100.f);
    s.key(Key::Home);
    check(slider.value() == 0.f);

    float cy = slider.bounds.y + slider.bounds.height * 0.5f;
    float midX = slider.bounds.x + slider.bounds.width * 0.5f;
    s.send(PointerButtonEvent{midX, cy, MouseButton::Left, true});
    check(std::abs(slider.value() - 50.f) <= 5.f);
    s.send(PointerMoveEvent{slider.bounds.right() - 10.f, cy});
    check(slider.value() == 100.f);
    s.send(PointerButtonEvent{slider.bounds.right() - 10.f, cy, MouseButton::Left, false});

    slider.setRange(10.f, 50.f);
    check(slider.value() == 50.f);
    check(!events.empty());
}

void testProgressBar(gfx::FontFace face) {
    Scene s(face);
    auto& bar = s.root.emplace<ProgressBar>(0.4f);
    bar.semanticId = "task/progress";
    s.frame(300, 40);
    check(bar.role == SemanticRole::ProgressBar);
    check(std::abs(bar.progress() - 0.4f) < 1e-4f);
    check(bar.value == "40%");

    bar.setProgress(1.5f);
    check(bar.progress() == 1.f);
    check(bar.value == "100%");

    bar.setIndeterminate(true);
    check(bar.indeterminate());
    check(bar.value == "indeterminate");
    s.frame(300, 40);
    float phase0 = bar.indeterminatePhase();
    s.advance(300);
    float phase1 = bar.indeterminatePhase();
    check(phase1 > phase0);
    s.advance(300);
    check(bar.indeterminatePhase() > phase1);

    bar.reducedMotion = true;
    s.frame(300, 40);
    check(std::abs(bar.indeterminatePhase() - 0.5f) < 1e-4f);
    check(!s.c.animator()->hasActive());

    bar.setIndeterminate(false);
    check(!bar.indeterminate());
    check(bar.value == "100%");
}

void testTabBar(gfx::FontFace face) {
    Scene s(face);
    auto& tabs = s.root.emplace<TabBar>();
    tabs.semanticId = "nav/tabs";
    auto& t0 = tabs.addTab("general", "General");
    auto& t1 = tabs.addTab("network", "Network");
    auto& t2 = tabs.addTab("about", "About");
    std::vector<std::string> keys;
    auto conn = tabs.changed.connect([&](std::string k) { keys.push_back(std::move(k)); });
    s.frame(400, 60);

    check(tabs.role == SemanticRole::TabList);
    check(t0.role == SemanticRole::Tab);
    check(t0.bounds.height >= 32.f);
    check(tabs.currentIndex() == 0);
    check(tabs.currentKey() == "general");
    check(t0.states.selected);
    check(std::ranges::none_of(semanticPrims(s, t0), [&](const auto& p) {
        return p.fill_rgba == s.c.theme.accent.rgba8() && near(p.y1, t0.bounds.bottom());
    }));
    check(!t1.states.selected);

    s.click(t1);
    check(tabs.currentIndex() == 1);
    check(tabs.currentKey() == "network");
    check(t1.states.selected);

    s.c.focus(&t1);
    s.key(Key::Right);
    check(tabs.currentIndex() == 2);
    check(s.c.focused() == &t2);
    s.key(Key::Home);
    check(tabs.currentIndex() == 0);
    s.key(Key::End);
    check(tabs.currentIndex() == 2);
    s.key(Key::Left);
    check(tabs.currentIndex() == 1);
    s.key(Key::Return);
    s.key(Key::Space);
    check(tabs.selectKey("general"));
    check(tabs.currentIndex() == 0);
    check(!tabs.selectKey("missing"));
    check(keys.size() >= 4);
}

void testSplitter(gfx::FontFace face) {
    Scene s(face);
    auto& split = s.root.emplace<Splitter>(Direction::Row, 0.5f);
    split.semanticId = "main/split";
    auto& left = split.emplace<Label>("Left pane");
    auto& right = split.emplace<Label>("Right pane");
    left.semanticId = "main/split/left";
    right.semanticId = "main/split/right";
    std::vector<float> ratios;
    auto conn = split.ratioChanged.connect([&](float r) { ratios.push_back(r); });
    s.frame(508, 200);

    check(split.role == SemanticRole::Splitter);
    check(split.first() == &left);
    check(split.second() == &right);
    auto div = split.dividerBounds();
    check(div.width == Splitter::dividerThickness);
    check(left.bounds.right() == div.x);
    check(right.bounds.x == div.right());
    check(left.bounds.intersected(right.bounds).empty());

    float divCx = div.x + div.width * 0.5f;
    float divCy = div.y + div.height * 0.5f;
    s.send(PointerMoveEvent{divCx, divCy});
    check(split.cursorShape() == window::CursorShape::ResizeEW);
    s.send(PointerButtonEvent{divCx, divCy, MouseButton::Left, true});
    s.send(PointerMoveEvent{350.f, divCy});
    s.send(PointerButtonEvent{350.f, divCy, MouseButton::Left, false});
    check(split.ratio() > 0.6f);
    check(left.bounds.width >= split.minPaneSize);
    check(right.bounds.width >= split.minPaneSize);

    split.setRatio(0.01f);
    check(split.ratio() >= 0.1f);
    check(left.bounds.width >= split.minPaneSize);
    split.setRatio(0.99f);
    check(split.ratio() <= 0.9f);
    check(right.bounds.width >= split.minPaneSize);

    s.c.focus(&split);
    float beforeKey = split.ratio();
    s.key(Key::Left);
    check(split.ratio() < beforeKey);
    s.key(Key::Right);
    check(split.ratio() > beforeKey - 0.05f);

    split.direction = Direction::Column;
    s.frame(300, 408);
    auto vdiv = split.dividerBounds();
    s.send(PointerMoveEvent{vdiv.x + vdiv.width * 0.5f, vdiv.y + vdiv.height * 0.5f});
    check(split.cursorShape() == window::CursorShape::ResizeNS);
    check(!ratios.empty());
}

void testImageView(gfx::FontFace face) {
    Scene s(face);
    auto& img = s.root.emplace<ImageView>("Preview");
    img.semanticId = "media/preview";
    img.setImage("checker_16", makeCheckerImage(16, 8));
    img.preferred = {120, 80};
    check(img.role == SemanticRole::Image);
    check(img.hasImage());

    auto findSpriteFlag = [&](ScaleMode mode, float radius) -> std::pair<std::uint16_t, size_t> {
        img.scaleMode = mode;
        img.cornerRadius = radius;
        s.frame(200, 120);
        std::uint16_t flag = 0xffffu;
        for (const auto& p : s.list.prims()) {
            if (p.kind == static_cast<uint8_t>(gfx::PrimKind::SpriteRgba)) flag = p.flags;
        }
        return {flag, s.list.clips().size()};
    };

    auto [fContain, clips0] = findSpriteFlag(ScaleMode::Contain, 0.f);
    check(fContain == gfx::Bilinear);
    auto [fCover, clips1] = findSpriteFlag(ScaleMode::Cover, 0.f);
    check(fCover == gfx::Bilinear);
    auto [fStretch, clips2] = findSpriteFlag(ScaleMode::Stretch, 8.f);
    check(fStretch == gfx::Bilinear);
    check(clips2 > clips0);
    auto [fExact, clips3] = findSpriteFlag(ScaleMode::PixelExact, 0.f);
    check(fExact == 0u);
    (void)clips1;
    (void)clips3;
}

void testToastHost(gfx::FontFace face) {
    Scene s(face);
    auto& host = s.root.emplace<ToastHost>();
    host.semanticId = "app/toasts";
    s.frame(640, 420);

    auto id1 = host.show("Saved", "Changes written", 1000, ToastSeverity::Success);
    auto id2 = host.show("Warning", "Disk almost full", 2000, ToastSeverity::Warning);
    auto id3 = host.show("Error", "Sync failed", 3000, ToastSeverity::Error);
    check(host.count() == 3);
    check(host.role == SemanticRole::Alert);

    s.advance(80);
    float midProgress = host.entranceProgress(id1);
    check(midProgress > 0.f);
    s.advance(250);
    check(host.entranceProgress(id1) == 1.f);

    s.frame(640, 420);
    auto report = agent::runAudits(s.root, s.c, s.list);
    check(report.passed);

    s.advance(750);
    check(host.count() == 2);
    check(host.dismiss(id2));
    check(host.count() == 1);
    check(!host.dismiss(id2));

    host.reducedMotion = true;
    auto id4 = host.show("Info", "Instant", 500, ToastSeverity::Info);
    check(host.entranceProgress(id4) == 1.f);
    s.advance(2500);
    check(host.count() == 0);
    check(id3 != id4);
}

void buildCompositeScene(OverlayStack& root) {
    auto& col = root.emplace<FlexBox>(Direction::Column, 10.f, 12.f);
    col.semanticId = "page";

    auto& tabs = col.emplace<TabBar>();
    tabs.semanticId = "page/tabs";
    tabs.addTab("overview", "Overview");
    tabs.addTab("details", "Details");

    auto& slider = col.emplace<Slider>(0.f, 100.f, 60.f, 5.f);
    slider.semanticId = "page/slider";
    slider.accessibleName = "Opacity";

    auto& bar = col.emplace<ProgressBar>(0.65f);
    bar.semanticId = "page/progress";

    auto& split = col.emplace<Splitter>(Direction::Row, 0.5f);
    split.semanticId = "page/splitter";
    split.preferred = {560, 140};
    auto& left = split.emplace<Label>("Left content");
    left.semanticId = "page/splitter/left";
    auto& img = split.emplace<ImageView>("Thumbnail");
    img.semanticId = "page/splitter/image";
    img.setImage("thumb_16", makeCheckerImage(16, 16));
    img.cornerRadius = 6.f;

    auto& toasts = root.emplace<ToastHost>();
    toasts.semanticId = "page/toasts";
    toasts.reducedMotion = true;
    toasts.show("Ready", "All systems nominal", 0, ToastSeverity::Info);
}

void testAuditsAndAgentBridge(gfx::FontFace face) {
    const std::array<Theme, 8> themes{
        Theme::Midnight, Theme::Graphite, Theme::Nord, Theme::SolarizedDark,
        Theme::Daylight, Theme::Paper,    Theme::Sage, Theme::Amber,
    };
    for (Theme theme : themes) {
        Scene s(face, theme);
        buildCompositeScene(s.root);
        s.frame(640, 420);
        auto report = agent::runAudits(s.root, s.c, s.list);
        check(report.passed);
    }

    Scene s(face, Theme::Daylight);
    buildCompositeScene(s.root);
    agent::AgentBridge bridge(s.root, s.c, 640, 420, false);
    auto reply = bridge.handleRequest(core::JsonValue::Object{
        {"jsonrpc", "2.0"}, {"id", 1}, {"method", "tree.query"}, {"params", core::JsonValue::Object{}}});
    auto* result = reply.getIf<core::JsonValue::Object>()->at("result").getIf<core::JsonValue::Object>();
    auto* nodes = result->at("nodes").getIf<core::JsonValue::Array>();
    check(nodes != nullptr);

    auto hasRole = [&](std::string_view expected) {
        return std::any_of(nodes->begin(), nodes->end(), [&](const core::JsonValue& item) {
            auto* obj = item.getIf<core::JsonValue::Object>();
            auto* role = obj ? obj->at("role").getIf<std::string>() : nullptr;
            return role && *role == expected;
        });
    };
    for (std::string_view r : {"Slider", "ProgressBar", "TabList", "Tab", "Splitter", "Image", "Alert"})
        check(hasRole(r));

    auto auditReply = bridge.handleRequest(core::JsonValue::Object{
        {"jsonrpc", "2.0"}, {"id", 2}, {"method", "audit.run"}, {"params", core::JsonValue::Object{}}});
    auto* auditRes =
        auditReply.getIf<core::JsonValue::Object>()->at("result").getIf<core::JsonValue::Object>();
    check(auditRes->at("passed") == core::JsonValue(true));
}

void testPlatformEvents(gfx::FontFace face) {
    Scene s(face, Theme::Daylight);
    auto& slider = s.root.emplace<Slider>(0.f, 100.f, 20.f, 1.f);
    slider.semanticId = "drag/slider";
    s.frame(260, 60);

    float cy = slider.bounds.y + slider.bounds.height * 0.5f;
    float x0 = slider.bounds.x + 40.f;
    s.send(PointerMoveEvent{x0, cy});
    check(s.c.hovered() == &slider);
    s.send(PointerButtonEvent{x0, cy, MouseButton::Left, true});
    check(s.c.captured() == &slider);

    check(s.sendPlatform(window::PointerLeaveEvent{}));
    check(s.c.hovered() == nullptr);
    check(!slider.hovered);
    check(s.c.captured() == &slider);

    float beforeDrag = slider.value();
    s.send(PointerMoveEvent{slider.bounds.right() - 10.f, cy});
    check(slider.value() > beforeDrag);
    s.send(PointerButtonEvent{slider.bounds.right() - 10.f, cy, MouseButton::Left, false});
    check(s.c.captured() == nullptr);

    Color initialWindow = s.c.theme.window;
    check(!s.c.followSystemTheme);
    check(!s.sendPlatform(window::ThemeChangedEvent{true}));
    check(s.c.theme.window == initialWindow);

    s.c.followSystemTheme = true;
    check(s.sendPlatform(window::ThemeChangedEvent{true}));
    check(s.c.theme.window == themeTokens(Theme::Midnight).window);
    check(s.sendPlatform(window::ThemeChangedEvent{false}));
    check(s.c.theme.window == themeTokens(Theme::Daylight).window);

    s.sendPlatform(window::WindowStateEvent{true, false, false});
    s.sendPlatform(window::FileDropEvent{10.f, 10.f, {"/tmp/a.txt"}});
}

void testLineEditFallbackAndWrap(gfx::FontFace primary) {
    check(primary.glyphId(0x4E00) == 0);
    auto cjkWide = makeSynthFace({0x4E00}, 1400);
    auto cjkNarrow = makeSynthFace({0x4E00}, 700);

    Scene s(primary);
    s.c.addFallbackFont(cjkWide);
    auto& edit = s.root.emplace<LineEdit>("\xe4\xb8\x80");
    edit.semanticId = "cjk/edit";
    s.frame(200, 40);

    float textX = edit.bounds.x + 8.f;
    float midY = edit.bounds.y + edit.bounds.height * 0.5f;
    s.click(textX + 8.f, midY);
    check(edit.cursor() == 0);
    s.click(textX + 12.f, midY);
    check(edit.cursor() == 3);

    gfx::FontCollection replaced(cjkNarrow);
    s.c.glyphs.fonts = replaced;
    check(s.c.font().glyphId(0x4E00) != 0);
    s.frame(200, 40);
    edit.select(0, 0);
    check(edit.cursor() == 0);
    s.click(textX + 8.f, midY);
    check(edit.cursor() == 3);

    auto wrapped = gfx::TextLayout::wrap("A\xc2\xad", primary, 14, 4.0, 1.0);
    check(wrapped.lines.size() == 1);
    check(wrapped.lines[0].beginByte == 0);
    check(wrapped.lines[0].endByte == 3);
    check(wrapped.lines[0].run.glyphs.size() == 1);

    auto wrappedMulti = gfx::TextLayout::wrap("A\xc2\xad\xc2\xad", primary, 14, 4.0, 1.0);
    check(wrappedMulti.lines.size() == 1);
}

void testWeightedTextAndWrapCache(gfx::FontFace face) {
    Scene s(face);
    auto& split = s.root.emplace<Splitter>(Direction::Row, 0.5f);
    split.firstCollapsible = true;
    split.minFirst = 120.f;
    split.emplace<Label>("Sidebar");
    auto& wrapped = split.emplace<Label>("Short metadata line for cache verification");
    wrapped.wordWrap = true;
    s.frame(600, 200);

    const auto missesBefore = s.c.shapeMisses;
    const float w400 = s.c.width("Unread Subject", 13.f, 400);
    const float w700 = s.c.width("Unread Subject", 13.f, 700);
    check(w400 > 0.f && w700 > 0.f);
    const auto missesAfterFirst = s.c.shapeMisses;
    check(missesAfterFirst >= missesBefore + 2);
    check(s.c.width("Unread Subject", 13.f, 400) == w400);
    check(s.c.width("Unread Subject", 13.f, 700) == w700);
    check(s.c.shapeMisses == missesAfterFirst);

    const auto wide1 = s.c.wrapText("Short metadata line", 13.f, 500.f, false, 700);
    const auto wide2 = s.c.wrapText("Short metadata line", 13.f, 420.f, false, 700);
    check(wide1.lines.size() == 1 && wide2.lines.size() == 1);
    check(wide1.width == wide2.width);

    // Dragging past the collapse clamp does not report spurious state changes.
    auto div = split.dividerBounds();
    s.send(PointerButtonEvent{div.x + 2.f, div.y + 10.f, MouseButton::Left, true});
    s.send(PointerMoveEvent{0.f, div.y + 10.f});
    check(split.ratio() == 0.f);
    check(!s.send(PointerMoveEvent{-40.f, div.y + 10.f}));
    s.send(PointerButtonEvent{-40.f, div.y + 10.f, MouseButton::Left, false});
}

} // namespace

int main() {
    try {
        auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        testSlider(*face);
        testProgressBar(*face);
        testTabBar(*face);
        testDocumentTabBar(*face);
        testSplitter(*face);
        testWeightedTextAndWrapCache(*face);
        testImageView(*face);
        testToastHost(*face);
        testAuditsAndAgentBridge(*face);
        testPlatformEvents(*face);
        testLineEditFallbackAndWrap(*face);
    } catch (const std::exception& e) {
        std::cerr << "test_desktop_controls failed at " << e.what() << '\n';
        return 1;
    }
    return 0;
}
