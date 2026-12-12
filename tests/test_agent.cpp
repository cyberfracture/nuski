#include <nuski/agent/agent_bridge.h>
#include <nuski/core/fs.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <fstream>
#include <future>
#include <iostream>
#include <sstream>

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

    ToolButton icon("*", "Favorite");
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
} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT).value();
        for (auto test : {semantics, editing, virtualRows, frame, stdio, socketRoundTrip, overlapAndHit,
                          clipping, truncation, contrastAudit, ownership})
            test(font);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
