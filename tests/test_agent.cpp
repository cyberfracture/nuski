// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/agent_bridge.h>
#include <nuski/core/fs.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <climits>
#include <cmath>
#include <fstream>
#include <future>
#include <iostream>
#include <sstream>
#include <unordered_set>

namespace {
using namespace nuski;
using namespace nuski::agent;
using namespace nuski::ui;
using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;
namespace fs = std::filesystem;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::string(#expr) + " at " + std::to_string(__LINE__)); } while (false)

template<class T>
const T& as(const Json& value) {
    auto* data = value.getIf<T>();
    if (!data) throw std::runtime_error("Unexpected JSON type in " + value.serialize());
    return *data;
}

const Json& get(const Json& value, const char* key) {
    return as<Object>(value).at(key);
}

Json request(std::string method, Object params = {}) {
    return Object{{"jsonrpc", "2.0"}, {"method", method}, {"id", 42}, {"params", std::move(params)}};
}

Json call(AgentBridge& bridge, std::string method, Object params = {}) {
    auto response = bridge.handleRequest(request(method, std::move(params)));
    CHECK(get(response, "jsonrpc") == Json("2.0"));
    CHECK(get(response, "id") == Json(42));
    if (as<Object>(response).contains("error")) throw std::runtime_error(response.serialize());
    return get(response, "result");
}

void rejected(AgentBridge& bridge, std::string method, Object params, std::string reason) {
    auto reply = bridge.handleRequest(request(method, std::move(params)));
    CHECK(get(get(reply, "error"), "message") == Json(reason));
}

struct Scratch {
    fs::path path = fs::temp_directory_path() / ("nuski-" + core::uuidV4().substr(0, 12));
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

void semantics(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column);
    auto& toggle = root.emplace<ToggleSwitch>("Notifications");
    toggle.semanticId = "notify";
    auto& input = root.emplace<LineEdit>("hidden");
    input.semanticId = "field";
    AgentBridge bridge(root, context, 300, 110);
    auto result = call(bridge, "tree.query", {{"role", "toggle"}, {"id", "notify"}, {"text", "ficat"}});
    auto& nodes = as<Array>(get(result, "nodes"));
    CHECK(nodes.size() == 1);
    auto& n = nodes.front();
    CHECK(get(n, "role") == Json("Toggle"));
    CHECK(get(n, "semanticId") == Json("notify"));
    CHECK(get(n, "name") == Json("Notifications"));
    CHECK(get(n, "bounds") == get(n, "clippedBounds"));
    CHECK(get(n, "textTruncated") == Json(false));
    CHECK(get(get(n, "states"), "checked") == Json(false));
    auto revision = get(result, "layoutRevision");
    auto clicked = call(bridge, "input.click", {{"id", "notify"}, {"expectRevision", revision}});
    CHECK(toggle.states.checked);
    CHECK(as<std::int64_t>(get(clicked, "layoutRevision")) > as<std::int64_t>(revision));
    rejected(bridge, "input.click", {{"id", "notify"}, {"expectRevision", revision}}, "STALE");
    CHECK(toggle.states.checked);
    call(bridge, "node.invoke", {{"semanticId", "notify"}});
    CHECK(!toggle.states.checked);
    auto last = bridge.layoutRevision();
    input.visible = false;
    rejected(bridge, "node.invoke", {{"id", "notify"}, {"expectRevision", last}}, "STALE");
    rejected(bridge, "input.type", {{"id", "field"}, {"text", "x"}}, "NOT_ACTIONABLE");
    root.states.enabled = false;
    rejected(bridge, "input.click", {{"id", "notify"}}, "NOT_ACTIONABLE");
    CHECK(input.text() == "hidden");
}

void editing(gfx::FontFace font) {
    UiContext context(font);
    LineEdit field;
    field.semanticId = "edit";
    AgentBridge bridge(field, context, 240, 34, false);
    call(bridge, "node.invoke", {{"id", "edit"}, {"action", "focus"}});
    CHECK(context.focused() == &field);
    call(bridge, "input.type", {{"id", "edit"}, {"text", "Hello!"}});
    CHECK(field.text() == "Hello!");
    call(bridge, "input.key", {{"id", "edit"}, {"key", "Backspace"}});
    CHECK(field.text() == "Hello");
    call(bridge, "input.drag", {{"id", "edit"}, {"x", 4}, {"y", 15}, {"toX", 220}, {"toY", 15}});
    CHECK(field.selectedText() == "Hello");
    CHECK(!context.captured());
    auto result = call(bridge, "tree.query", {{"text", "Hello"}});
    auto nodes = as<Array>(get(result, "nodes"));
    CHECK(nodes.size() == 1);
    CHECK(get(nodes.front(), "value") == Json("Hello"));
    field.select(5, 5);
    rejected(bridge, "input.type", {{"id", "edit"}, {"text", "!"},
                                    {"expectRevision", get(result, "layoutRevision")}}, "STALE");
    CHECK(field.text() == "Hello");
    rejected(bridge, "input.drag", {{"id", "edit"}, {"toX", 17}}, "Invalid params");
    CHECK(!context.captured());
}

void virtualRows(gfx::FontFace font) {
    UiContext context(font);
    VirtualList list({{"a", "First", ""}, {"b", "Second", ""}, {"c", "Third", ""}});
    list.semanticId = "list";
    AgentBridge bridge(list, context, 240, 96);
    auto result = call(bridge, "tree.query", {{"role", "ListItem"}});
    CHECK(as<Array>(get(result, "nodes")).size() == 2);
    call(bridge, "input.click", {{"id", "list/b"}});
    CHECK(list.currentIndex() == 1);
    call(bridge, "input.scroll", {{"id", "list"}, {"deltaY", 48}});
    CHECK(list.offset() == 48);
    rejected(bridge, "input.click", {{"id", "list/a"}}, "NOT_ACTIONABLE");
}

class DeferredLabel : public Label {
public:
    DeferredLabel() : Label("Before") {}
    void paint(Painter& p, UiContext& c) override {
        Label::paint(p, c);
        if (accessibleName == "Pending")
            c.loop->post([this] { accessibleName = "After"; });
    }
};

void frame(gfx::FontFace font) {
    HeadlessEventLoop loop;
    UiContext context(font, themeTokens(), &loop);
    DeferredLabel label;
    AgentBridge bridge(label, context, 160, 40);
    auto first = call(bridge, "frame.settle");
    loop.addTimer(100, false, [&] { loop.post([&] { label.accessibleName = "Pending"; }); });
    auto settled = call(bridge, "frame.settle");
    CHECK(label.accessibleName == "After");
    CHECK(get(first, "frameDigest") != get(settled, "frameDigest"));
    CHECK(call(bridge, "frame.settle") == settled);
    Scratch tmp;
    CHECK(fs::create_directory(tmp.path));
    auto path = tmp.path / "frame.png";
    auto captured = call(bridge, "frame.screenshot", {{"path", path.string()}});
    CHECK(captured == settled);
    std::ifstream file(path, std::ios::binary);
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
    auto png = gfx::decodePng(bytes);
    CHECK(png);
    CHECK(png->width == 160);
    CHECK(png->height == 40);
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : png->pixels) hash = (hash ^ byte) * 1099511628211ull;
    CHECK(hash == bridge.frameDigest());
    auto repeating = loop.addTimer(10, true, [] {});
    rejected(bridge, "frame.settle", {}, "NOT_SETTLED");
    CHECK(loop.cancelTimer(repeating));
}

void stdio(gfx::FontFace font) {
    UiContext context(font);
    Button button("Run");
    AgentBridge bridge(button, context, 100, 40);
    std::istringstream lines("bad json\n{\"jsonrpc\":\"2.0\",\"method\":\"tree.query\"}\n" +
                             request("tree.query").serialize() + "\n");
    std::ostringstream output;
    bridge.serveStdio(lines, output);
    std::istringstream responses(output.str());
    std::string line;
    CHECK(std::getline(responses, line));
    CHECK(get(get(Json::parse(line).value(), "error"), "code") == Json(-32700));
    CHECK(std::getline(responses, line));
    CHECK(get(Json::parse(line).value(), "id") == Json(42));
    CHECK(!std::getline(responses, line));
    rejected(bridge, "nonexistent", {}, "Method not found");
    auto batch = bridge.handleRequest(Array{request("tree.query"), request("audit.run")});
    CHECK(as<Array>(batch).size() == 2);
}

void socketRoundTrip(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column);
    root.emplace<LineEdit>("SECRET=private");
    root.emplace<Label>("https://private.example/");
    AgentBridge bridge(root, context, 300, 100);
    Scratch tmp;
    auto path = tmp.path / "agent.sock";
    CHECK(!bridge.listening());
    CHECK(bridge.startSocket(path));
#ifndef _WIN32
    CHECK((fs::status(tmp.path).permissions() & fs::perms::mask) == fs::perms::owner_all);
    auto rw = fs::perms::owner_read | fs::perms::owner_write;
    CHECK((fs::status(path).permissions() & fs::perms::mask) == rw);
#endif
    auto client = std::async(std::launch::async, [path] {
        core::LocalSocket socket;
        CHECK(socket.connect(path, core::Framing::Newline, 5000));
        CHECK(socket.sendJson(request("tree.query"), 5000));
        auto result = socket.receiveJson(5000).value();
        CHECK(get(result, "id") == Json(42));
        CHECK(result.serialize().find("private") == std::string::npos);
        CHECK(result.serialize().find("[redacted]") != std::string::npos);
        CHECK(result.serialize().find("\"cursor\"") == std::string::npos);
        CHECK(socket.sendJson(request("tree.query", {{"text", "private"}}), 5000));
        auto filtered = socket.receiveJson(5000).value();
        CHECK(as<Array>(get(get(filtered, "result"), "nodes")).empty());
    });
    CHECK(bridge.serveConnection(5000));
    client.get();
    bridge.stopSocket();
    CHECK(!bridge.listening());
    CHECK(!fs::exists(path));
}

void clean(AgentBridge& bridge) {
    auto report = bridge.audit();
    if (!report.passed) throw std::runtime_error(report.toJson().serialize());
    CHECK(report.violations.empty());
}

void violation(const AuditReport& report, std::string name, std::string id) {
    CHECK(!report.passed);
    CHECK(get(report.toJson(), "passed") == Json(false));
    for (auto& issue : report.violations)
        if (issue.audit == name && issue.semanticId == id) return;
    throw std::runtime_error("Missing " + name + " in " + report.toJson().serialize());
}

void overlapAndHit(gfx::FontFace font) {
    UiContext context(font);
    Widget root;
    auto& button = root.emplace<ToggleSwitch>("Apply");
    button.semanticId = "apply";
    auto& cover = root.emplace<Widget>();
    cover.semanticId = "cover";
    cover.visible = false;
    AgentBridge bridge(root, context, 200, 40);
    clean(bridge);
    cover.visible = true;
    auto report = bridge.audit();
    violation(report, "SiblingOverlap", "cover");
    violation(report, "HitTargetOcclusion", "apply");
    rejected(bridge, "input.click", {{"id", "apply"}}, "OCCLUDED");
    CHECK(!button.states.checked);
    CHECK(get(call(bridge, "audit.run"), "passed") == Json(false));
    cover.visible = false;
    clean(bridge);
}

void clipping(gfx::FontFace font) {
    UiContext context(font);
    FlexBox row;
    auto& button = row.emplace<Button>("Save");
    button.semanticId = "save";
    button.preferred.width = 100;
    button.flexShrink = 0;
    AgentBridge passing(row, context, 95, 40);
    clean(passing);
    AgentBridge failing(row, context, 94, 40);
    violation(failing.audit(), "UnintendedClipping", "save");
}

void truncation(gfx::FontFace font) {
    UiContext context(font);
    Label label("A very long line of text");
    label.semanticId = "title";
    AgentBridge bridge(label, context, 50, 40);
    violation(bridge.audit(), "SilentTruncation", "title");
    label.allowElide = true;
    clean(bridge);
    label.allowElide = false;
    label.accessibleName = "OK";
    clean(bridge);
}

class PaintedLabel : public Label {
public:
    PaintedLabel() : Label("Sample") {}
    Color backdrop{255, 255, 255};
    void paint(Painter& p, UiContext& c) override {
        c.fill(p, bounds, backdrop);
        Label::paint(p, c);
    }
};

void contrastAudit(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {0, 0, 0};
    context.theme.text = {0, 0, 0};
    PaintedLabel label;
    label.semanticId = "contrast";
    AgentBridge bridge(label, context, 210, 60);
    clean(bridge);
    label.backdrop = {0, 0, 0};
    violation(bridge.audit(), "DrawListWcagContrast", "contrast");
    label.backdrop = {255, 255, 255};
    context.theme.text = {135, 135, 135};
    violation(bridge.audit(), "DrawListWcagContrast", "contrast");
    label.fontSize = 24;
    clean(bridge);
    context.theme.text = {0, 0, 0, 32};
    violation(bridge.audit(), "DrawListWcagContrast", "contrast");

    class RawToolButton final : public ToolButton {
    public:
        using ToolButton::ToolButton;
        void paint(Painter& p, UiContext& c) override {
            if (auto* m = mask()) m->draw(p, c, inset(bounds, 7.f, 7.f), c.theme.text);
        }
    };
    RawToolButton icon("*", "Favorite");
    icon.semanticId = "star";
    icon.setMask("star", gfx::MaskImage{2, 2, {255, 255, 255, 255}});
    AgentBridge tool(icon, context, 34, 34);
    context.theme.window = {255, 255, 255};
    context.theme.text = {135, 135, 135};
    clean(tool);
    context.theme.text = {180, 180, 180};
    violation(tool.audit(), "DrawListWcagContrast", "star");
}

class WheelControl : public Button {
public:
    bool consume{};
    bool onScroll(const ScrollEvent&, UiContext&) override { return consume; }
};

void ownership(gfx::FontFace font) {
    UiContext context(font);
    ScrollArea root;
    root.semanticId = "page";
    auto& column = root.emplace<FlexBox>(Direction::Column);
    auto& child = column.emplace<WheelControl>();
    child.semanticId = "nested";
    column.emplace<Widget>().preferred.height = 300;
    AgentBridge bridge(root, context, 220, 100);
    clean(bridge);
    CHECK(root.offset() == 0);
    call(bridge, "input.scroll", {{"id", "nested"}, {"deltaY", 12}});
    CHECK(root.offset() == 12);
    clean(bridge);
    CHECK(root.offset() == 12);
    child.consume = true;
    violation(bridge.audit(), "ScrollOwnership", "nested");
    CHECK(root.offset() == 12);
}

class ClippedOverlayLabel : public Label {
public:
    ClippedOverlayLabel() : Label("Contrast") {}
    std::uint8_t overlayAlpha{};
    void paint(Painter& p, UiContext& c) override {
        c.fill(p, bounds, {255, 255, 255});
        p.pushClip(c.physical(inset(bounds, 4, 4)), gfx::CornerRadii::uniform(10 * c.scale));
        c.fill(p, bounds, {0, 0, 0, overlayAlpha});
        c.text(p, inset(bounds, 14, 0), accessibleName, c.theme.text, fontSize);
        p.popClip();
    }
};

void contrastTranslucentAndClip(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {0, 0, 0};
    ClippedOverlayLabel label;
    label.semanticId = "overlay";
    AgentBridge bridge(label, context, 200, 50);
    clean(bridge);
    label.overlayAlpha = 180;
    violation(bridge.audit(), "DrawListWcagContrast", "overlay");
    label.overlayAlpha = 255;
    context.theme.text = {255, 255, 255};
    clean(bridge);
}

void tofuAndTargetSize(gfx::FontFace font) {
    UiContext context(font);
    Label tofu("\xEE\x80\x80");
    tofu.semanticId = "tofu";
    AgentBridge tofuBridge(tofu, context, 160, 40);
    violation(tofuBridge.audit(), "MissingGlyphTofu", "tofu");
    tofu.accessibleName = "Clean";
    clean(tofuBridge);
    CHECK(as<std::int64_t>(get(call(tofuBridge, "perf.counters"), "missingGlyphs")) >= 1);

    FlexBox row;
    auto& small = row.emplace<ToolButton>("x", "Tiny");
    small.semanticId = "tiny";
    small.preferred = {20, 20};
    small.flexShrink = 0;
    AgentBridge tinyBridge(row, context, 100, 40);
    violation(tinyBridge.audit(), "MinTargetSize", "tiny");
    small.preferred = {24, 24};
    clean(tinyBridge);

    ScrollArea scroll;
    scroll.semanticId = "scroller";
    auto& col = scroll.emplace<FlexBox>(Direction::Column, 4.f);
    col.emplace<Button>("First").semanticId = "first";
    col.emplace<Button>("Second").semanticId = "second";
    AgentBridge partial(scroll, context, 180, 50);
    clean(partial);
}

class TrapButton : public Button {
public:
    using Button::Button;
    UiContext* ctx{};
    Widget* redirect{};
    bool trap{};
    void onFocus(bool focused) override {
        if (focused && trap && ctx) ctx->focus(redirect);
    }
};

void auditFocusPolicies(gfx::FontFace font) {
    UiContext context(font);
    Splitter root;
    auto& left = root.emplace<FlexBox>(Direction::Column);
    auto& first = left.emplace<Button>("First");
    auto& ignored = left.emplace<Widget>();
    ignored.states.focusable = true;
    ignored.focusPolicy = FocusPolicy::None;
    ignored.preferred.height = 4;
    root.emplace<Button>("Second");
    gfx::DrawList frame;
    context.RenderFrame(root, frame, 420, 160);
    context.focus(&first, FocusReason::Pointer);
    CHECK(root.focusable() && !ignored.focusable());
    const auto report = runAudits(root, context, frame);
    if (!report.passed) throw std::runtime_error(report.toJson().serialize());
    CHECK(context.focused() == &first && !context.focusVisible());
    AgentBridge bridge(root, context, 420, 160);
    clean(bridge);
    CHECK(context.focused() == &first && !context.focusVisible());
    context.setFocusVisible(true);
    clean(bridge);
    CHECK(context.focusVisible());
}

void focusTraversalAndPreservation(gfx::FontFace font) {
    UiContext context(font);
    ScrollArea scroll;
    scroll.semanticId = "scroll";
    auto& col = scroll.emplace<FlexBox>(Direction::Column, 6.f);
    auto& first = col.emplace<Button>("First");
    first.semanticId = "first";
    auto& trap = col.emplace<TrapButton>("Trap");
    trap.semanticId = "trap";
    trap.ctx = &context;
    trap.redirect = &first;
    auto& third = col.emplace<Button>("Third");
    third.semanticId = "third";
    col.emplace<Widget>().preferred.height = 200;
    AgentBridge bridge(scroll, context, 220, 140);
    call(bridge, "input.hover", {{"id", "first"}});
    call(bridge, "node.invoke", {{"id", "third"}, {"action", "focus"}});
    CHECK(context.hovered() == &first);
    CHECK(context.focused() == &third);
    clean(bridge);
    CHECK(context.hovered() == &first);
    CHECK(context.focused() == &third);
    trap.trap = true;
    violation(bridge.audit(), "FocusTraversal", "trap");
    CHECK(context.focused() == &third);
    trap.trap = false;
    clean(bridge);
}

class DragRecorder : public Widget {
public:
    DragRecorder() : Widget(SemanticRole::Button) { states.focusable = true; }
    std::vector<std::pair<float, float>> moves;
    bool onPointer(const PointerButtonEvent&, UiContext&) override { return true; }
    bool onMove(const PointerMoveEvent& e, UiContext& c) override {
        if (c.captured() == this) moves.emplace_back(e.x, e.y);
        return true;
    }
};

void configureAndInput(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column, 6);
    auto& list = root.emplace<VirtualList>(
        std::vector<VirtualList::Item>{{"a", "Alpha", ""}, {"b", "Beta", ""}});
    list.semanticId = "list";
    list.preferred.height = 100;
    auto& drag = root.emplace<DragRecorder>();
    drag.semanticId = "drag";
    drag.preferred = {120, 30};
    std::string rightKey, activeKey;
    list.keep(list.contextMenuRequested.connect([&](std::string key, float, float) { rightKey = key; }));
    list.keep(list.activated.connect([&](std::string key, bool) { activeKey = key; }));
    AgentBridge bridge(root, context, 220, 150);

    auto cfg = call(bridge, "view.configure",
                    {{"width", 220}, {"height", 150}, {"scale", 2}, {"theme", "Midnight"}});
    CHECK(get(cfg, "physicalWidth") == Json(440));
    CHECK(get(cfg, "physicalHeight") == Json(300));
    CHECK(context.scale == 2.0f);
    CHECK(context.theme.window == themeTokens(Theme::Midnight).window);
    rejected(bridge, "view.configure", {{"theme", "NoSuchTheme"}}, "Invalid params");

    Scratch tmp;
    CHECK(fs::create_directory(tmp.path));
    auto shot = tmp.path / "hidpi.png";
    call(bridge, "frame.screenshot", {{"path", shot.string()}});
    std::ifstream file(shot, std::ios::binary);
    auto png = gfx::decodePng(std::vector<std::uint8_t>{std::istreambuf_iterator<char>(file), {}});
    CHECK(png && png->width == 440 && png->height == 300);

    call(bridge, "input.hover", {{"id", "drag"}});
    CHECK(context.hovered() == &drag && drag.hovered);
    call(bridge, "input.hover", {{"x", -10}, {"y", -10}});
    CHECK(context.hovered() == nullptr);

    call(bridge, "input.click", {{"id", "list/a"}, {"button", "right"}});
    CHECK(rightKey == "a");
    call(bridge, "input.click", {{"id", "list/b"}, {"clickCount", 2}, {"mods", 2}});
    CHECK(activeKey == "b");
    rejected(bridge, "input.click", {{"id", "list/a"}, {"button", "extra"}}, "Invalid params");
    rejected(bridge, "input.click", {{"id", "list/a"}, {"clickCount", 4}}, "Invalid params");

    auto bx = drag.bounds.x, by = drag.bounds.y + 10;
    call(bridge, "input.drag",
         {{"id", "drag"}, {"x", bx + 10}, {"y", by}, {"toX", bx + 90}, {"toY", by}, {"steps", 4}});
    CHECK(drag.moves.size() == 4);
    CHECK(drag.moves.back().first == bx + 90);
}

void clockWaitPerfAndOversizedStdio(gfx::FontFace font) {
    HeadlessEventLoop loop;
    UiContext context(font, themeTokens(), &loop);
    ToggleSwitch toggle("Sync");
    toggle.semanticId = "sync";
    AgentBridge bridge(toggle, context, 200, 40);

    loop.addTimer(150, false, [&] { toggle.setChecked(true); });
    call(bridge, "clock.advance", {{"ms", 100}});
    CHECK(!toggle.states.checked);
    call(bridge, "clock.advance", {{"ms", 60}});
    CHECK(toggle.states.checked);

    loop.addTimer(120, false, [&] { context.focus(&toggle); });
    auto waited = call(bridge, "wait.for",
                       {{"selector", Object{{"id", "sync"}}}, {"state", "focused"}, {"timeoutMs", 500}});
    CHECK(get(waited, "matched") == Json(true));
    CHECK(as<std::int64_t>(get(waited, "elapsedMs")) >= 120);
    rejected(bridge, "wait.for", {{"id", "sync"}, {"state", "pressed"}, {"timeoutMs", 64}}, "TIMEOUT");

    auto counters = call(bridge, "perf.counters");
    CHECK(as<std::int64_t>(get(counters, "primCount")) > 0);
    CHECK(as<std::int64_t>(get(counters, "clipCount")) >= 1);
    CHECK(as<std::int64_t>(get(counters, "maskAtlasPages")) >= 1);
    CHECK(as<std::int64_t>(get(counters, "spriteAtlasPages")) >= 0);
    CHECK(as<std::int64_t>(get(counters, "missingGlyphs")) == 0);
    CHECK(as<std::int64_t>(get(counters, "layoutRevision")) == bridge.layoutRevision());

    std::string oversized(core::LocalSocket::maxMessageBytes + 16, 'a');
    std::istringstream lines(oversized + "\n" + request("perf.counters").serialize() + "\n");
    std::ostringstream output;
    bridge.serveStdio(lines, output);
    std::istringstream responses(output.str());
    std::string firstLine, secondLine;
    CHECK(std::getline(responses, firstLine));
    CHECK(get(get(Json::parse(firstLine).value(), "error"), "code") == Json(-32600));
    CHECK(std::getline(responses, secondLine));
    CHECK(get(Json::parse(secondLine).value(), "id") == Json(42));
}

void luminanceLutAccuracy(gfx::FontFace) {
    for (unsigned i = 0; i <= 255; ++i) {
        const double srgb = static_cast<double>(i) / 255.0;
        const double expected = srgb <= 0.04045 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
        const auto ch = static_cast<std::uint8_t>(i);
        const double actual = relativeLuminance({ch, ch, ch});
        CHECK(std::abs(actual - expected) < 1e-12);
    }
    CHECK(std::abs(contrast({255, 255, 255}, {0, 0, 0}) - 21.0) < 1e-12);
}

class ClippedLowContrastWidget : public Widget {
public:
    bool roundedClip{};
    void paint(Painter& p, UiContext& c) override {
        if (roundedClip) {
            auto region = c.glyphs.mask("corner-dot", gfx::MaskImage{2, 2, {255, 255, 255, 255}});
            if (!region) return;
            p.pushClip(c.physical({0, 0, 40, 40}), gfx::CornerRadii::uniform(20 * c.scale));
            p.drawGlyph(c.physical({0, 0, 2, 2}), *region, UiContext::rgba({250, 250, 250}), 0u);
            p.popClip();
            return;
        }
        p.pushClip(c.physical({0, 0, 20, 20}));
        c.text(p, {60, 0, 120, 30}, "Hidden", {250, 250, 250}, 14);
        p.popClip();
    }
};

void contrastUniformFastPath(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {16, 16, 16};
    FlexBox root(Direction::Column, 4);
    auto& first = root.emplace<Label>("Uniform pass");
    first.semanticId = "uniform/pass";
    auto& second = root.emplace<Label>("Second label");
    second.semanticId = "uniform/second";
    AgentBridge bridge(root, context, 220, 80);
    clean(bridge);

    context.theme.text = {135, 135, 135};
    first.fontSize = 24;
    second.fontSize = 24;
    clean(bridge);
    second.fontSize = 14;
    violation(bridge.audit(), "DrawListWcagContrast", "uniform/second");

    Label low("Faint");
    low.semanticId = "uniform/low";
    context.theme.text = {230, 230, 230};
    AgentBridge lowBridge(low, context, 160, 40);
    auto lowReport = lowBridge.audit();
    violation(lowReport, "DrawListWcagContrast", "uniform/low");
    CHECK(std::abs(lowReport.violations.front().actual - contrast({230, 230, 230}, {255, 255, 255})) < 1e-9);

    low.accessibleName = "";
    clean(lowBridge);
    low.accessibleName = "   ";
    clean(lowBridge);

    ToolButton emptyMask("", "Blank");
    emptyMask.semanticId = "uniform/empty-mask";
    emptyMask.setMask("blank-2x2", gfx::MaskImage{2, 2, {0, 0, 0, 0}});
    AgentBridge maskBridge(emptyMask, context, 34, 34);
    clean(maskBridge);

    ClippedLowContrastWidget clipped;
    clipped.semanticId = "uniform/clipped";
    AgentBridge clippedBridge(clipped, context, 200, 50);
    clean(clippedBridge);
    clipped.roundedClip = true;
    clean(clippedBridge);
}

class LayeredTranslucentPanel : public Label {
public:
    LayeredTranslucentPanel() : Label("Layered") {}
    bool coverOpaque{};
    void paint(Painter& p, UiContext& c) override {
        c.fill(p, inset(bounds, 4, 4), {255, 255, 255}, 10);
        c.outline(p, inset(bounds, 4, 4), {180, 180, 180}, 10);
        c.fill(p, inset(bounds, 12, 12), {0, 0, 0, 110});
        c.fill(p, inset(bounds, 12, 12), {0, 0, 0, 110});
        if (coverOpaque) c.fill(p, bounds, {255, 255, 255});
        c.text(p, inset(bounds, 20, 0), accessibleName, c.theme.text, fontSize);
    }
};

void contrastMaterializedAndLayered(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {255, 255, 255};
    LayeredTranslucentPanel panel;
    panel.semanticId = "layered";
    AgentBridge bridge(panel, context, 220, 120);
    clean(bridge);
    context.theme.text = {0, 0, 0};
    violation(bridge.audit(), "DrawListWcagContrast", "layered");
    panel.coverOpaque = true;
    clean(bridge);
    context.theme.text = {255, 255, 255};
    violation(bridge.audit(), "DrawListWcagContrast", "layered");
}

class ColoredLabel : public Label {
public:
    ColoredLabel(std::string text, float size, Color color) : Label(std::move(text), size), ink(color) {}
    Color ink;
    void paint(Painter& p, UiContext& c) override {
        textTruncated = c.text(p, bounds, accessibleName, ink, fontSize);
    }
};

void contrastCollidingSemanticHashes(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    FlexBox firstOrder(Direction::Column, 4);
    firstOrder.semanticId = "hash-root";
    auto& smallA = firstOrder.emplace<ColoredLabel>("Small", 14.f, Color{0, 0, 0});
    smallA.semanticId = "shared-id";
    auto& largeA = firstOrder.emplace<ColoredLabel>("Large", 24.f, Color{135, 135, 135});
    largeA.semanticId = "shared-id";
    AgentBridge bridgeA(firstOrder, context, 240, 90);
    clean(bridgeA);
    smallA.ink = {135, 135, 135};
    violation(bridgeA.audit(), "DrawListWcagContrast", "shared-id");

    FlexBox reverseOrder(Direction::Column, 4);
    reverseOrder.semanticId = "hash-root-rev";
    auto& largeB = reverseOrder.emplace<ColoredLabel>("Large", 24.f, Color{135, 135, 135});
    largeB.semanticId = "shared-id";
    auto& smallB = reverseOrder.emplace<ColoredLabel>("Small", 14.f, Color{0, 0, 0});
    smallB.semanticId = "shared-id";
    AgentBridge bridgeB(reverseOrder, context, 240, 90);
    clean(bridgeB);
    smallB.ink = {135, 135, 135};
    violation(bridgeB.audit(), "DrawListWcagContrast", "shared-id");
}

bool hasA11yUpdate(const Array& updates, std::string_view kind, std::string_view id) {
    for (const auto& item : updates) {
        if (get(item, "kind") != Json(std::string(kind))) continue;
        if (id.empty() || get(item, "semanticId") == Json(std::string(id))) return true;
    }
    return false;
}

void a11yPollUpdates(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column, 6);
    root.semanticId = "a11y/root";
    auto& label = root.emplace<Label>("Initial");
    label.semanticId = "a11y/label";
    auto& edit = root.emplace<LineEdit>("SECRET=token");
    edit.semanticId = "a11y/edit";
    {
        AgentBridge bridge(root, context, 300, 120, true);
        call(bridge, "tree.query");
        CHECK(context.accessibilityObserver() == nullptr);

        auto first = call(bridge, "a11y.pollUpdates");
        CHECK(context.accessibilityObserver() != nullptr);
        CHECK(get(first, "overflowed") == Json(false));
        const auto& created = as<Array>(get(first, "updates"));
        CHECK(hasA11yUpdate(created, "Created", "a11y/label"));
        CHECK(hasA11yUpdate(created, "Created", "a11y/edit"));
        CHECK(first.serialize().find("token") == std::string::npos);

        auto empty = call(bridge, "a11y.pollUpdates");
        CHECK(as<Array>(get(empty, "updates")).empty());
        CHECK(get(empty, "overflowed") == Json(false));

        label.accessibleName = "Updated";
        edit.setText("Changed");
        context.focus(&edit);
        context.announce("Operation done", {}, true);
        auto delta = call(bridge, "a11y.pollUpdates");
        const auto& changes = as<Array>(get(delta, "updates"));
        CHECK(hasA11yUpdate(changes, "NameChanged", "a11y/label"));
        CHECK(hasA11yUpdate(changes, "ValueChanged", "a11y/edit"));
        CHECK(hasA11yUpdate(changes, "FocusChanged", "a11y/edit"));
        CHECK(hasA11yUpdate(changes, "Announcement", ""));
    }
    CHECK(context.accessibilityObserver() == nullptr);
}

const Object* findA11yUpdate(const Array& updates, std::string_view kind, std::string_view id) {
    for (const auto& item : updates) {
        if (get(item, "kind") != Json(std::string(kind))) continue;
        if (id.empty() || get(item, "semanticId") == Json(std::string(id))) return &as<Object>(item);
    }
    return nullptr;
}

void a11yRedactsToastBody(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column);
    root.semanticId = "toast/root";
    auto& toasts = root.emplace<ToastHost>();
    toasts.semanticId = "toast/host";
    toasts.reducedMotion = true;

    {
        AgentBridge redacted(root, context, 360, 160, true);
        call(redacted, "a11y.pollUpdates");
        toasts.show("Backup complete", "Sensitive payload body", 0, ToastSeverity::Success);
        auto polled = call(redacted, "a11y.pollUpdates");
        CHECK(polled.serialize().find("Sensitive payload body") == std::string::npos);
        const auto* ann = findA11yUpdate(as<Array>(get(polled, "updates")), "Announcement", "");
        CHECK(ann != nullptr);
        CHECK(ann->at("name") == Json("Backup complete"));
        CHECK(ann->at("value") == Json("[redacted]"));
        CHECK(ann->at("polite") == Json(true));
    }

    {
        AgentBridge plain(root, context, 360, 160, false);
        call(plain, "a11y.pollUpdates");
        toasts.show("Alert", "Disk details", 0, ToastSeverity::Error);
        auto polled = call(plain, "a11y.pollUpdates");
        const auto* ann = findA11yUpdate(as<Array>(get(polled, "updates")), "Announcement", "");
        CHECK(ann != nullptr);
        CHECK(ann->at("name") == Json("Alert"));
        CHECK(ann->at("value") == Json("Disk details"));
        CHECK(ann->at("polite") == Json(false));
    }
}

void a11ySemanticIdAlignmentAndVirtualList(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column, 4.f);
    root.semanticId = "align";
    auto& hidden = root.emplace<Label>("Hidden");
    hidden.visible = false;
    auto& shown = root.emplace<Button>("Shown");
    auto& vlist = root.emplace<VirtualList>(
        std::vector<VirtualList::Item>{{"a", "Alpha", ""}, {"b", "Beta", ""}, {"c", "Gamma", ""}});
    vlist.semanticId = "align/vlist";
    vlist.preferred.height = 96.f;
    vlist.flexShrink = 0;

    AgentBridge bridge(root, context, 300, 160, false);
    auto queried = call(bridge, "tree.query", {{"role", "Button"}});
    const auto& qNodes = as<Array>(get(queried, "nodes"));
    CHECK(qNodes.size() == 1);
    CHECK(get(qNodes.front(), "semanticId") == Json("align/@1"));

    auto init = call(bridge, "a11y.pollUpdates");
    const auto& created = as<Array>(get(init, "updates"));
    CHECK(hasA11yUpdate(created, "Created", "align/@1"));
    CHECK(hasA11yUpdate(created, "Created", "align/vlist/a"));
    CHECK(hasA11yUpdate(created, "Created", "align/vlist/b"));
    CHECK(!hasA11yUpdate(created, "Created", "align/vlist/c"));

    context.focus(&shown);
    auto focused = call(bridge, "a11y.pollUpdates");
    CHECK(hasA11yUpdate(as<Array>(get(focused, "updates")), "FocusChanged", "align/@1"));

    vlist.scrollTo(48.f);
    auto scrolled = call(bridge, "a11y.pollUpdates");
    const auto& delta = as<Array>(get(scrolled, "updates"));
    CHECK(hasA11yUpdate(delta, "Created", "align/vlist/c"));
    CHECK(hasA11yUpdate(delta, "Removed", "align/vlist/a"));
}

void tableTreeScrollAdvancesRevision(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column, 4.f);
    root.semanticId = "rev/root";
    auto& table = root.emplace<TableView>();
    table.semanticId = "rev/table";
    table.preferred.height = 100.f;
    table.setColumns({{"c0", "Col0", 200.f}, {"c1", "Col1", 200.f}});
    std::vector<std::vector<std::string>> rows;
    for (int i = 0; i < 30; ++i) rows.push_back({"A" + std::to_string(i), "B" + std::to_string(i)});
    table.setRows(std::move(rows));

    auto& tree = root.emplace<TreeView>();
    tree.semanticId = "rev/tree";
    tree.preferred.height = 90.f;
    std::vector<TreeView::Node> nodes;
    for (int i = 0; i < 20; ++i) {
        nodes.push_back({"n" + std::to_string(i), "Node " + std::to_string(i), {}, {}, false});
    }
    tree.setRoots(std::move(nodes));

    AgentBridge bridge(root, context, 260, 220, false);
    auto r0 = as<std::int64_t>(get(call(bridge, "tree.query"), "layoutRevision"));
    table.scrollTo(0.f, 64.f);
    auto r1 = as<std::int64_t>(get(call(bridge, "tree.query"), "layoutRevision"));
    CHECK(r1 > r0);
    table.scrollTo(40.f, 64.f);
    auto r2 = as<std::int64_t>(get(call(bridge, "tree.query"), "layoutRevision"));
    CHECK(r2 > r1);
    tree.scrollTo(45.f);
    auto r3 = as<std::int64_t>(get(call(bridge, "tree.query"), "layoutRevision"));
    CHECK(r3 > r2);
}

void tableColumnResizeAdvancesRevision(gfx::FontFace font) {
    UiContext context(font);
    TableView table;
    table.semanticId = "col/table";
    table.setColumns({{"c0", "Col0", 120.f}, {"c1", "Col1", 120.f}});
    table.setRows({{"A0", "B0"}, {"A1", "B1"}});

    AgentBridge bridge(table, context, 240, 120, false);
    auto rev0 = get(call(bridge, "tree.query"), "layoutRevision");

    table.setColumns({{"c0", "Col0", 160.f}, {"c1", "Col1", 80.f}});
    rejected(bridge, "input.click",
             {{"id", "col/table"}, {"expectRevision", rev0}}, "STALE");

    auto rev1 = get(call(bridge, "tree.query"), "layoutRevision");
    CHECK(as<std::int64_t>(rev1) > as<std::int64_t>(rev0));
    call(bridge, "input.click", {{"id", "col/table"}, {"expectRevision", rev1}});
}

void dataViewModelRevisionAdvancesRevision(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column, 4.f);
    root.semanticId = "mrev/root";
    auto& table = root.emplace<TableView>();
    table.semanticId = "mrev/table";
    table.preferred.height = 100.f;
    table.setColumns({{"c0", "Col0", 120.f}, {"c1", "Col1", 120.f}});
    table.setRows({{"A0", "B0"}, {"A1", "B1"}});

    auto& tree = root.emplace<TreeView>();
    tree.semanticId = "mrev/tree";
    tree.preferred.height = 80.f;
    tree.setRoots({{"n0", "First", "", {}, false}, {"n1", "Second", "", {}, false}});

    AgentBridge bridge(root, context, 260, 200, false);
    auto rev0 = get(call(bridge, "tree.query"), "layoutRevision");

    // Reversing two rows preserves rowCount, bounds, and scroll offsets.
    table.setRows({{"A1", "B1"}, {"A0", "B0"}});
    rejected(bridge, "input.click",
             {{"id", "mrev/table"}, {"expectRevision", rev0}}, "STALE");
    auto rev1 = get(call(bridge, "tree.query"), "layoutRevision");
    CHECK(as<std::int64_t>(rev1) > as<std::int64_t>(rev0));
    call(bridge, "input.click", {{"id", "mrev/table"}, {"expectRevision", rev1}});

    auto tRev0 = get(call(bridge, "tree.query"), "layoutRevision");
    // Reversing two tree roots preserves visibleRowCount, bounds, and scrollY.
    tree.setRoots({{"n1", "Second", "", {}, false}, {"n0", "First", "", {}, false}});
    rejected(bridge, "input.click",
             {{"id", "mrev/tree"}, {"expectRevision", tRev0}}, "STALE");
    auto tRev1 = get(call(bridge, "tree.query"), "layoutRevision");
    CHECK(as<std::int64_t>(tRev1) > as<std::int64_t>(tRev0));
    call(bridge, "input.click", {{"id", "mrev/tree"}, {"expectRevision", tRev1}});
}

bool hasBufferedKind(const std::vector<A11yUpdate>& updates, A11yUpdateKind kind,
                     std::string_view id) {
    for (const auto& u : updates) {
        if (u.kind != kind) continue;
        if (id.empty() || u.semanticId == id) return true;
    }
    return false;
}

void a11yMultiObserverCoexistence(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column, 4.f);
    root.semanticId = "coex";
    auto& lbl = root.emplace<Label>("Before");
    lbl.semanticId = "coex/lbl";

    BufferedA11yObserver appObs;
    context.setAccessibilityObserver(&appObs);
    gfx::DrawList dl;
    context.RenderFrame(root, dl, 240.f, 80.f);
    CHECK(hasBufferedKind(appObs.drain(), A11yUpdateKind::Created, "coex/lbl"));

    {
        AgentBridge bridge(root, context, 240, 80, false);
        auto init = call(bridge, "a11y.pollUpdates");
        CHECK(hasA11yUpdate(as<Array>(get(init, "updates")), "Created", "coex/lbl"));
        CHECK(!hasBufferedKind(appObs.drain(), A11yUpdateKind::Created, "coex/lbl"));

        lbl.accessibleName = "During";
        context.announce("Live", "Detail", true);
        auto polled = call(bridge, "a11y.pollUpdates");
        const auto& bridgeUpdates = as<Array>(get(polled, "updates"));
        CHECK(hasA11yUpdate(bridgeUpdates, "NameChanged", "coex/lbl"));
        CHECK(hasA11yUpdate(bridgeUpdates, "Announcement", ""));
        auto appUpdates = appObs.drain();
        CHECK(hasBufferedKind(appUpdates, A11yUpdateKind::NameChanged, "coex/lbl"));
        CHECK(hasBufferedKind(appUpdates, A11yUpdateKind::Announcement, ""));
    }

    CHECK(context.accessibilityObserver() == &appObs);
    lbl.accessibleName = "After";
    context.RenderFrame(root, dl, 240.f, 80.f);
    CHECK(hasBufferedKind(appObs.drain(), A11yUpdateKind::NameChanged, "coex/lbl"));
    context.setAccessibilityObserver(nullptr);
    CHECK(context.accessibilityObserver() == nullptr);
}

const AuditViolation* findViolation(const AuditReport& report, std::string_view audit,
                                    std::string_view semanticId = {}) {
    for (const auto& issue : report.violations) {
        if (issue.audit != audit) continue;
        if (semanticId.empty() || issue.semanticId == semanticId) return &issue;
    }
    return nullptr;
}

void viewportPixelCapRejection(gfx::FontFace font) {
    UiContext context(font);
    Button btn("Cap");
    btn.semanticId = "cap/btn";
    bool ctorThrew = false;
    try {
        AgentBridge oversized(btn, context, 8192, 4096);
        (void)oversized;
    } catch (const std::invalid_argument&) {
        ctorThrew = true;
    }
    CHECK(ctorThrew);

    AgentBridge bridge(btn, context, 200, 100);
    CHECK(bridge.settle());
    const auto digest0 = bridge.frameDigest();
    CHECK(bridge.hasCoherentPixels());

    rejected(bridge, "view.configure", {{"width", 4097}, {"height", 4096}, {"scale", 1}},
             "Invalid params");
    rejected(bridge, "view.configure", {{"width", 4096}, {"height", 4096}, {"scale", 2}},
             "Invalid params");
    CHECK(bridge.frameDigest() == digest0);
    CHECK(bridge.hasCoherentPixels());

    auto ok = call(bridge, "view.configure", {{"width", 320}, {"height", 160}, {"scale", 2}});
    CHECK(get(ok, "physicalWidth") == Json(640));
    CHECK(get(ok, "physicalHeight") == Json(320));
}

void artifactRootConfinement(gfx::FontFace font) {
    UiContext context(font);
    Button btn("Shot");
    btn.semanticId = "shot/btn";
    AgentBridge bridge(btn, context, 160, 60);

    Scratch rootDir;
    Scratch outsideDir;
    CHECK(fs::create_directories(rootDir.path / "sub"));
    CHECK(fs::create_directories(outsideDir.path));
    bridge.setArtifactRoot(rootDir.path);
    CHECK(bridge.hasArtifactRoot());

    call(bridge, "frame.screenshot", {{"path", "ok.png"}});
    CHECK(fs::exists(rootDir.path / "ok.png"));
    CHECK(bridge.screenshot("sub/nested.png"));
    CHECK(fs::exists(rootDir.path / "sub/nested.png"));

    rejected(bridge, "frame.screenshot", {{"path", (rootDir.path / "abs.png").string()}},
             "Invalid params");
    rejected(bridge, "frame.screenshot", {{"path", "../escape.png"}}, "Invalid params");
    rejected(bridge, "frame.screenshot", {{"path", "sub/../../escape.png"}}, "Invalid params");
    rejected(bridge, "frame.screenshot", {{"path", "."}}, "Invalid params");
    CHECK(!bridge.screenshot(std::string("nul\0byte.png", 12)));

#ifndef _WIN32
    fs::create_directory_symlink(outsideDir.path, rootDir.path / "link_dir");
    fs::create_symlink(outsideDir.path / "stolen.png", rootDir.path / "link_file.png");
    rejected(bridge, "frame.screenshot", {{"path", "link_dir/out.png"}}, "Invalid params");
    rejected(bridge, "frame.screenshot", {{"path", "link_file.png"}}, "Invalid params");
    CHECK(!bridge.screenshot("link_dir/direct.png"));
    CHECK(!fs::exists(outsideDir.path / "out.png"));
    CHECK(!fs::exists(outsideDir.path / "stolen.png"));
#endif
}

class CustomPasswordWidget : public Widget {
public:
    CustomPasswordWidget() : Widget(SemanticRole::TextInput, "PIN") { states.focusable = true; }
    std::optional<A11yTextInfo> semanticTextInfo() const override {
        return A11yTextInfo{0, 0, value.size(), true, false, false};
    }
};

void unconditionalPasswordFloor(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column, 4.f);
    root.semanticId = "auth/root";
    auto& pwd = root.emplace<LineEdit>("TopSecret99!");
    pwd.semanticId = "auth/pwd";
    pwd.passwordMode = true;
    pwd.select(1, 5);
    auto& pin = root.emplace<CustomPasswordWidget>();
    pin.semanticId = "auth/pin";
    pin.value = "PinCode4242";
    auto& bad = root.emplace<Label>("Contains TopSecret99!");
    bad.semanticId = "auth/leak-TopSecret99!";
    bad.preferred = {30.f, 24.f};

    AgentBridge bridge(root, context, 240, 120, false);
    auto queried = call(bridge, "tree.query");
    const auto serialized = queried.serialize();
    CHECK(serialized.find("TopSecret99!") == std::string::npos);
    CHECK(serialized.find("PinCode4242") == std::string::npos);

    auto pwdNodes = as<Array>(get(call(bridge, "tree.query", {{"id", "auth/pwd"}}), "nodes"));
    CHECK(pwdNodes.size() == 1);
    const auto& pwdObj = as<Object>(pwdNodes.front());
    CHECK(!pwdObj.contains("value"));
    CHECK(!pwdObj.contains("anchor"));
    CHECK(!pwdObj.contains("cursor"));

    auto pinNodes = as<Array>(get(call(bridge, "tree.query", {{"id", "auth/pin"}}), "nodes"));
    CHECK(pinNodes.size() == 1);
    CHECK(!as<Object>(pinNodes.front()).contains("value"));
    CHECK(as<Array>(get(call(bridge, "tree.query", {{"text", "TopSecret"}}), "nodes")).empty());

    auto updates = call(bridge, "a11y.pollUpdates");
    CHECK(updates.serialize().find("TopSecret99!") == std::string::npos);
    CHECK(updates.serialize().find("PinCode4242") == std::string::npos);
    const auto* pwdUpd = findA11yUpdate(as<Array>(get(updates, "updates")), "Created", "auth/pwd");
    CHECK(pwdUpd != nullptr && !pwdUpd->contains("value"));

    auto auditRes = call(bridge, "audit.run");
    CHECK(auditRes.serialize().find("TopSecret99!") == std::string::npos);
    CHECK(bridge.settle());
    auto passiveRes = call(bridge, "audit.passive");
    CHECK(passiveRes.serialize().find("TopSecret99!") == std::string::npos);
}

void removedPasswordUpdates(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column);
    auto& pwd = root.emplace<LineEdit>("HiddenText");
    pwd.semanticId = "auth/password";
    pwd.passwordMode = true;
    AgentBridge bridge(root, context, 240, 120, false);
    call(bridge, "a11y.pollUpdates");

    // A password field can appear and disappear entirely between polls.
    auto& pin = root.emplace<CustomPasswordWidget>();
    pin.semanticId = "auth/pin";
    pin.value = "HiddenPin";
    CHECK(bridge.settle());
    (void)root.take(pin);
    (void)root.take(pwd);
    auto& plain = root.emplace<LineEdit>("Public");
    plain.semanticId = "auth/password";

    const auto response = call(bridge, "a11y.pollUpdates");
    const auto& updates = as<Array>(get(response, "updates"));
    for (auto id : {"auth/password", "auth/pin"}) {
        const auto* removed = findA11yUpdate(updates, "Removed", id);
        CHECK(removed != nullptr);
        CHECK(!removed->contains("value"));
    }
    CHECK(response.serialize().find("Hidden") == std::string::npos);
    const auto* created = findA11yUpdate(updates, "Created", "auth/password");
    CHECK(created != nullptr);
    CHECK(created->at("value") == Json("Public"));
}

void removedPasswordCopies(gfx::FontFace font) {
    UiContext context(font);
    FlexBox root(Direction::Column);
    const std::string secret = "RemovedPass42!";
    auto& pwd = root.emplace<LineEdit>(secret);
    pwd.passwordMode = true;
    root.emplace<Label>("Copied " + secret).semanticId = "auth/copy";
    AgentBridge bridge(root, context, 240, 120, false);
    call(bridge, "a11y.pollUpdates");
    context.announce("Saved " + secret, "Details " + secret);
    CHECK(bridge.settle());
    root.take(pwd).reset();

    const auto tree = call(bridge, "tree.query", {{"id", "auth/copy"}});
    const auto& nodes = as<Array>(get(tree, "nodes"));
    CHECK(nodes.size() == 1);
    CHECK(get(nodes.front(), "name") == Json("[redacted]"));
    CHECK(tree.serialize().find(secret) == std::string::npos);
    const auto poll = call(bridge, "a11y.pollUpdates");
    const auto* ann = findA11yUpdate(as<Array>(get(poll, "updates")), "Announcement", "");
    CHECK(ann != nullptr);
    CHECK(ann->at("name") == Json("[redacted]"));
    CHECK(ann->at("value") == Json("[redacted]"));
    CHECK(poll.serialize().find(secret) == std::string::npos);

    root.emplace<Button>("A").semanticId = secret;
    root.emplace<Button>("B").semanticId = secret;
    const auto error = bridge.handleRequest(
        request("input.click", {{"id", secret}, {"diagnostics", true}}));
    CHECK(get(get(error, "error"), "message") == Json("AMBIGUOUS_ID"));
    CHECK(error.serialize().find(secret) == std::string::npos);
}

void sessionHelloAndDetailedFailure(gfx::FontFace font) {
    HeadlessEventLoop loop;
    UiContext context(font, themeTokens(), &loop);
    Widget root;
    root.semanticId = "hello/root";
    auto& dupA = root.emplace<Button>("A");
    dupA.semanticId = "dup";
    auto& dupB = root.emplace<Button>("B");
    dupB.semanticId = "dup";
    auto& target = root.emplace<Button>("Target");
    target.semanticId = "hello/target";
    auto& cover = root.emplace<Widget>();
    cover.semanticId = "hello/cover";

    AgentBridge bridge(root, context, 240, 80, true);
    CHECK(bridge.settle());
    auto hello = call(bridge, "session.hello");
    CHECK(get(hello, "protocolVersion") == Json(2));
    CHECK(get(hello, "clock") == Json("virtual"));
    CHECK(get(hello, "renderer") == Json("software"));
    CHECK(get(hello, "artifactRootConfigured") == Json(false));
    CHECK(get(get(hello, "redaction"), "redactValues") == Json(true));
    CHECK(get(get(hello, "redaction"), "passwordFloor") == Json(true));
    CHECK(as<std::int64_t>(get(hello, "snapshotRevision")) >= 1);
    CHECK(!as<Array>(get(hello, "capabilities")).empty());

    Scratch tmp;
    bridge.setArtifactRoot(tmp.path);
    CHECK(get(call(bridge, "session.hello"), "artifactRootConfigured") == Json(true));

    // Legacy call preserves exact error.data shape (layoutRevision only).
    auto legacyErr = bridge.handleRequest(request("input.click", {{"id", "hello/target"}}));
    const auto& legacyData = as<Object>(get(get(legacyErr, "error"), "data"));
    CHECK(get(get(legacyErr, "error"), "message") == Json("OCCLUDED"));
    CHECK(legacyData.size() == 1 && legacyData.contains("layoutRevision"));

    // Extended diagnostics surface structured occludedBy / matches / reason.
    auto diagOcc = bridge.handleRequest(
        request("input.click", {{"id", "hello/target"}, {"diagnostics", true}}));
    const auto& occData = as<Object>(get(get(diagOcc, "error"), "data"));
    CHECK(get(occData.at("occludedBy"), "semanticId") == Json("hello/cover"));
    CHECK(occData.contains("probedPoint"));

    auto diagDup = bridge.handleRequest(
        request("input.click", {{"id", "dup"}, {"diagnostics", true}}));
    CHECK(get(get(diagDup, "error"), "message") == Json("AMBIGUOUS_ID"));
    CHECK(as<Array>(get(get(get(diagDup, "error"), "data"), "matches")).size() == 2);

    auto diagMiss = bridge.handleRequest(
        request("input.click", {{"id", "missing"}, {"diagnostics", true}}));
    CHECK(get(get(diagMiss, "error"), "data").getIf<Object>()->at("reason") == Json("not_found"));
}

void enrichedAuditsAndSemanticIdOptions(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255};
    context.theme.text = {230, 230, 230};
    Widget root;
    root.semanticId = "enr/root";
    auto& a = root.emplace<Button>("A");
    a.semanticId = "enr/a";
    auto& b = root.emplace<Label>("Low contrast");
    b.semanticId = "enr/b";

    AgentBridge bridge(root, context, 200, 50, false);
    const auto report = bridge.audit();
    const auto* overlap = findViolation(report, "SiblingOverlap", "enr/b");
    CHECK(overlap != nullptr);
    CHECK(overlap->relatedNodeId == a.nodeId());
    CHECK(overlap->relatedSemanticId == "enr/a");
    CHECK(overlap->hintCode == "SIBLING_OVERLAP");
    CHECK(overlap->details.contains("overflowX"));

    const auto* contrastIssue = findViolation(report, "DrawListWcagContrast", "enr/b");
    CHECK(contrastIssue != nullptr);
    CHECK(contrastIssue->hintCode == "CONTRAST_LOW");
    CHECK(contrastIssue->details.contains("inkHex"));
    CHECK(contrastIssue->details.contains("bgHex"));
    CHECK(contrastIssue->details.contains("bgProvenance"));

    // Strict semantic IDs + duplicate semantic IDs + custom minTargetSizePx.
    context.theme.text = {16, 16, 16};
    FlexBox form(Direction::Column, 6.f);
    form.semanticId = "form/root";
    auto& anon = form.emplace<Button>("Anon");
    anon.preferred = {30.f, 30.f};
    auto& dup1 = form.emplace<Button>("First");
    dup1.semanticId = "form/dup";
    dup1.preferred = {30.f, 30.f};
    auto& dup2 = form.emplace<Button>("Second");
    dup2.semanticId = "form/dup";
    dup2.preferred = {30.f, 30.f};

    AgentBridge formBridge(form, context, 240, 160, false);
    CHECK(formBridge.settle());
    clean(formBridge);

    AuditOptions strictOpts{true, true, 36.0};
    const auto strictActive = formBridge.audit(strictOpts);
    CHECK(findViolation(strictActive, "MissingSemanticId") != nullptr);
    const auto* dupIssue = findViolation(strictActive, "DuplicateSemanticId", "form/dup");
    CHECK(dupIssue != nullptr && dupIssue->relatedNodeId == dup1.nodeId());
    CHECK(findViolation(strictActive, "MinTargetSize", "form/dup") != nullptr);

    auto rpcPassive = call(formBridge, "audit.passive",
                           {{"strictSemanticIds", true},
                            {"checkDuplicateSemanticIds", true},
                            {"minTargetSizePx", 36}});
    CHECK(get(rpcPassive, "passed") == Json(false));
    const auto& rpcViolations = as<Array>(get(rpcPassive, "violations"));
    CHECK(rpcViolations.size() >= 3);
    std::unordered_set<std::string> audits;
    for (const auto& issue : rpcViolations) audits.insert(as<std::string>(get(issue, "audit")));
    CHECK(audits.contains("MissingSemanticId"));
    CHECK(audits.contains("DuplicateSemanticId"));
    CHECK(audits.contains("MinTargetSize"));
}

void coherentPixelsAndIncompleteAudit(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {0, 0, 0, 0};
    context.theme.text = {16, 16, 16};
    Label label("TransparentBg");
    label.semanticId = "coh/label";

    AgentBridge bridge(label, context, 180, 40, false);
    CHECK(!bridge.hasCoherentPixels());
    const auto initial = bridge.auditPassive();
    CHECK(!initial.passed && initial.incomplete && initial.incompleteReason == "no_rendered_frame");

    // Refresh without present leaves pixels incoherent; transparent window needs pixel fallback.
    call(bridge, "tree.query");
    CHECK(!bridge.hasCoherentPixels());
    CHECK(get(call(bridge, "session.hello"), "hasCoherentPixels") == Json(false));
    const auto incoherent = bridge.auditPassive();
    CHECK(!incoherent.passed && incoherent.incomplete);
    CHECK(incoherent.incompleteReason == "coherent_pixels_unavailable");

    CHECK(bridge.settle());
    CHECK(bridge.hasCoherentPixels());
    CHECK(bridge.drawRevision() == bridge.pixelRevision());

    // Oversized contrast canvas (> 16 Mi pixels) marks report.incomplete instead of silently passing.
    gfx::DrawList frame;
    context.RenderFrame(label, frame, 180.f, 40.f, 1.f);
    auto snap = context.semanticSnapshot();
    CHECK(snap != nullptr);
    const auto hugeReport = auditPassive(frame, *snap, {}, 5000, 5000, &context);
    CHECK(!hugeReport.passed && hugeReport.incomplete);
    CHECK(hugeReport.incompleteReason == "contrast_pixel_budget_exceeded");
    const auto pixelsOnly = auditPassive(frame, *snap, {}, 5000, 5000);
    CHECK(!pixelsOnly.passed && pixelsOnly.incomplete);
    CHECK(pixelsOnly.incompleteReason == "contrast_pixel_budget_exceeded");
}

void contrastPixelBudget(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {255, 255, 255, 255};
    gfx::DrawList frame;
    gfx::Painter painter(frame);
    painter.drawGlyph({0, 1, 1, 1}, gfx::AtlasRegion{{0, 0, 1, 1}}, {0, 0, 0, 255});

    const auto huge = auditPassive(frame, {}, {}, UINT_MAX, 1, &context);
    CHECK(huge.incomplete && huge.incompleteReason == "contrast_pixel_budget_exceeded");
    CHECK(auditPassive(frame, {}, {}, 4096, 4096, &context).passed);
    // Exactly at the limit the pixel-only path still requires a framebuffer.
    const auto exact = auditPassive(frame, {}, {}, 4096, 4096);
    CHECK(exact.incomplete && exact.incompleteReason == "coherent_pixels_unavailable");
    for (auto* ctx : {&context, static_cast<UiContext*>(nullptr)}) {
        const auto over = auditPassive(frame, {}, {}, 4096, 4097, ctx);
        CHECK(over.incomplete && over.incompleteReason == "contrast_pixel_budget_exceeded");
        const auto empty = auditPassive(frame, {}, {}, 0, 1, ctx);
        CHECK(empty.incompleteReason == "coherent_pixels_unavailable");
        CHECK(auditPassive(frame, {}, {}, 1, 0, ctx).incompleteReason == empty.incompleteReason);
    }
}

void blackOnWhitePixelContrast(gfx::FontFace font) {
    UiContext context(font);
    context.theme.window = {0, 0, 0, 0};
    gfx::DrawList frame;
    gfx::Painter painter(frame);
    painter.drawGlyph({0, 1, 1, 1}, gfx::AtlasRegion{{0, 0, 1, 1}}, {0, 0, 0, 255});
    // The ring contains black ink above the glyph and pure white below it.
    std::vector<std::uint8_t> pixels{0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255, 255};
    CHECK(auditPassive(frame, {}, pixels, 1, 3, &context).passed);
    CHECK(auditPassive(frame, {}, pixels, 1, 3).passed);
    pixels[8] = pixels[9] = pixels[10] = 0;
    const auto low = auditPassive(frame, {}, pixels, 1, 3, &context);
    violation(low, "DrawListWcagContrast", "");
}

class ThrowingPaint : public Widget {
public:
    struct PaintFailure {};
    bool fail{};
    void paint(Painter& p, UiContext& c) override {
        c.fill(p, bounds, {255, 255, 255});
        if (fail) throw PaintFailure{};
    }
};

void failedPaintInvalidatesFrame(gfx::FontFace font) {
    UiContext context(font);
    ThrowingPaint root;
    AgentBridge bridge(root, context, 120, 60);
    CHECK(bridge.settle());
    CHECK(bridge.hasCoherentPixels());
    const auto before = bridge.drawRevision();
    root.fail = true;
    try {
        bridge.settle();
        CHECK(false);
    } catch (const ThrowingPaint::PaintFailure&) {
    }
    CHECK(bridge.drawRevision() == before + 1);
    CHECK(bridge.pixelRevision() == before);
    CHECK(!bridge.hasCoherentPixels());
    CHECK(bridge.snapshotRevision() == 0);
    const auto failed = bridge.auditPassive();
    CHECK(failed.incomplete && !failed.passed);
    root.fail = false;
    CHECK(bridge.settle());
    CHECK(bridge.hasCoherentPixels());
    CHECK(bridge.auditPassive().passed);
}

void sharedContextSnapshotIsolation(gfx::FontFace font) {
    UiContext context(font);
    Button first("First");
    first.semanticId = "first";
    Button second("Second");
    second.semanticId = "second";
    AgentBridge a(first, context, 160, 60);
    AgentBridge b(second, context, 160, 16);
    CHECK(a.settle());
    CHECK(a.auditPassive().passed);
    const auto revision = a.snapshotRevision();
    CHECK(b.settle());
    violation(b.auditPassive(), "MinTargetSize", "second");
    CHECK(b.snapshotRevision() != revision);
    const auto hello = call(a, "session.hello");
    CHECK(as<std::int64_t>(get(hello, "snapshotRevision")) == static_cast<std::int64_t>(revision));
    CHECK(get(hello, "hasCoherentPixels") == Json(a.hasCoherentPixels()));
    const auto isolated = a.auditPassive();
    CHECK(a.snapshotRevision() == revision);
    CHECK(!isolated.passed && isolated.incomplete);
    CHECK(isolated.incompleteReason == "snapshot_generation_mismatch");
    CHECK(isolated.violations.empty());
    CHECK(a.settle());
    CHECK(a.auditPassive().passed);
}

class SelfMutatingScrollControl : public Button {
public:
    explicit SelfMutatingScrollControl(int& calls) : Button("ScrollMut"), calls_(calls) {}
    int& calls_;
    Widget* container{};
    Widget* victim{};
    bool onScroll(const ScrollEvent&, UiContext&) override {
        ++calls_;
        if (container && victim) {
            auto* v = victim;
            victim = nullptr;
            (void)container->take(*v);
        }
        if (container) {
            auto* c = container;
            container = nullptr;
            (void)c->take(*this);
        }
        return false;
    }
};

class SelfMutatingFocusButton : public Button {
public:
    explicit SelfMutatingFocusButton(int& calls) : Button("FocusMut"), calls_(calls) {}
    int& calls_;
    Widget* container{};
    Widget* victim{};
    void onFocus(bool focused) override {
        if (!focused || !container) return;
        ++calls_;
        if (victim) {
            auto* v = victim;
            victim = nullptr;
            (void)container->take(*v);
        }
        auto* c = container;
        container = nullptr;
        (void)c->take(*this);
    }
};

void activeAuditCallbackMutationSafety(gfx::FontFace font) {
    UiContext context(font);
    int scrollCalls = 0;
    int focusCalls = 0;
    ScrollArea scroll;
    scroll.semanticId = "mut/scroll";
    auto& col = scroll.emplace<FlexBox>(Direction::Column, 4.f);
    col.semanticId = "mut/col";
    auto& scrollMut = col.emplace<SelfMutatingScrollControl>(scrollCalls);
    scrollMut.semanticId = "mut/scroll-btn";
    auto& scrollVictim = col.emplace<Button>("ScrollVictim");
    scrollVictim.semanticId = "mut/scroll-victim";
    scrollMut.container = &col;
    scrollMut.victim = &scrollVictim;

    auto& focusMut = col.emplace<SelfMutatingFocusButton>(focusCalls);
    focusMut.semanticId = "mut/focus-btn";
    auto& focusVictim = col.emplace<Button>("FocusVictim");
    focusVictim.semanticId = "mut/focus-victim";
    focusMut.container = &col;
    focusMut.victim = &focusVictim;
    col.emplace<Widget>().preferred.height = 300.f;

    AgentBridge bridge(scroll, context, 240, 120, false);
    (void)bridge.audit();
    CHECK(scrollCalls == 1);
    CHECK(focusCalls == 1);
    CHECK(col.find("mut/scroll-btn") == nullptr);
    CHECK(col.find("mut/scroll-victim") == nullptr);
    CHECK(col.find("mut/focus-btn") == nullptr);
    CHECK(col.find("mut/focus-victim") == nullptr);
    CHECK(col.children().size() == 1);
}
} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT).value();
        for (auto test : {semantics, editing, virtualRows, frame, stdio, overlapAndHit,
                          clipping, truncation, contrastAudit, ownership, contrastTranslucentAndClip,
                          tofuAndTargetSize, auditFocusPolicies, focusTraversalAndPreservation, configureAndInput,
                          clockWaitPerfAndOversizedStdio, luminanceLutAccuracy, contrastUniformFastPath,
                          contrastMaterializedAndLayered, contrastCollidingSemanticHashes,
                          a11yPollUpdates, a11yRedactsToastBody,
                          a11ySemanticIdAlignmentAndVirtualList,
                          tableTreeScrollAdvancesRevision, tableColumnResizeAdvancesRevision,
                          dataViewModelRevisionAdvancesRevision,
                          a11yMultiObserverCoexistence, viewportPixelCapRejection,
                          artifactRootConfinement, unconditionalPasswordFloor, removedPasswordUpdates,
                          removedPasswordCopies, sessionHelloAndDetailedFailure,
                          enrichedAuditsAndSemanticIdOptions, coherentPixelsAndIncompleteAudit,
                          contrastPixelBudget, blackOnWhitePixelContrast,
                          failedPaintInvalidatesFrame, sharedContextSnapshotIsolation,
                          activeAuditCallbackMutationSafety, socketRoundTrip})
            test(font);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
