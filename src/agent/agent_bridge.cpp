#include <nuski/agent/agent_bridge.h>
#include <nuski/core/fs.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <cctype>
#include <istream>
#include <ostream>

namespace nuski::agent {
namespace {
using namespace ui;
using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;
using Integer = std::int64_t;
using View = std::string_view;

struct Failure {
    int code;
    const char* message;
};
constexpr Failure invalid{-32602, "Invalid params"};
constexpr Failure unavailable{-32002, "NOT_ACTIONABLE"};

Json error(const Json& id, Failure failure, Integer revision = 0) {
    Object detail{{"code", failure.code}, {"message", failure.message},
                  {"data", Object{{"layoutRevision", revision}}}};
    return Object{{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(detail)}};
}

const Json& field(const Object& params, const char* name) {
    static const Json missing;
    auto it = params.find(name);
    return it == params.end() ? missing : it->second;
}

View stringParam(const Object& params, const char* name, View fallback = {}) {
    if (!params.contains(name)) return fallback;
    auto* text = field(params, name).getIf<std::string>();
    if (!text) throw invalid;
    return *text;
}

float number(const Json& value) {
    double n;
    if (auto* i = value.getIf<Integer>()) n = double(*i);
    else if (auto* d = value.getIf<double>()) n = *d;
    else throw invalid;
    if (!std::isfinite(n) || std::abs(n) > 1e8) throw invalid;
    return float(n);
}

float coordinate(const Object& params, const char* name, float fallback) {
    return params.contains(name) ? number(field(params, name)) : fallback;
}

std::string lower(View text) {
    std::string result(text);
    for (auto& ch : result) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return result;
}

View roleName(SemanticRole role) {
    static constexpr View roles[]{"Window", "Panel", "Label", "Button", "Toggle", "CheckBox",
                                  "Radio", "Segmented", "ComboBox", "TextInput", "TextArea",
                                  "List", "ListItem", "ScrollArea", "Menu", "MenuItem",
                                  "Dialog", "NavItem"};
    return roles[static_cast<size_t>(role)];
}

Object bounds(RectF b) {
    return {{"x", b.x}, {"y", b.y}, {"width", b.width}, {"height", b.height}};
}

Object states(SemanticStates s, bool visible) {
    return {{"enabled", s.enabled}, {"focusable", s.focusable}, {"focused", s.focused},
            {"checked", s.checked}, {"selected", s.selected}, {"expanded", s.expanded},
            {"pressed", s.pressed}, {"visible", visible}};
}

struct Node {
    Widget* widget;
    std::string id, parent;
    SemanticRole role;
    View name, value;
    SemanticStates state;
    RectF box, clip;
    bool truncated;
};

void listItems(VirtualList& list, const std::string& parent, std::vector<Node>& nodes) {
    for (size_t i = 0; i < list.items().size(); ++i) {
        auto box = list.itemBounds(i);
        if (box.y >= list.clippedBounds.bottom()) break;
        auto clip = box.intersected(list.clippedBounds);
        if (clip.empty()) continue;
        auto state = list.states;
        state.selected = list.currentIndex() == i;
        state.focused &= state.selected;
        auto& item = list.items()[i];
        nodes.push_back({&list, list.itemId(i), parent, SemanticRole::ListItem,
                         item.title, item.key, state, box, clip, false});
    }
}

void collect(Widget& w, const std::string& parent, size_t index, std::vector<Node>& nodes) {
    if (!w.visible) return;
    auto id = w.semanticId.empty() ? parent + "/@" + std::to_string(index) : w.semanticId;
    nodes.push_back({&w, id, parent, w.role, w.accessibleName, w.value, w.states,
                     w.bounds, w.clippedBounds, w.textTruncated});
    if (auto* list = dynamic_cast<VirtualList*>(&w)) listItems(*list, id, nodes);
    size_t childIndex = 0;
    for (auto& child : w.children()) collect(*child, id, childIndex++, nodes);
}

std::vector<Node> tree(Widget& root) {
    std::vector<Node> nodes;
    collect(root, {}, 0, nodes);
    return nodes;
}

bool sensitive(View text) {
    auto s = lower(text);
    for (auto marker : {"://", "mailto:", "=", "$", "env:", "bearer "})
        if (s.find(marker) != View::npos) return true;
    return false;
}

View safe(View text, bool redact) {
    return redact && sensitive(text) ? View("[redacted]") : text;
}

Object describe(const Node& n, bool redact) {
    View value = redact && !n.value.empty() ? View("[redacted]") : n.value;
    View name = n.name == n.value ? value : safe(n.name, redact);
    auto state = n.state;
    state.enabled = n.widget->interactive();
    Object result{{"semanticId", safe(n.id, redact)}, {"parentId", safe(n.parent, redact)},
                  {"role", roleName(n.role)}, {"name", name}, {"value", value},
                  {"states", states(state, !n.clip.empty())}, {"bounds", bounds(n.box)},
                  {"clippedBounds", bounds(n.clip)}, {"textTruncated", n.truncated}};
    if (auto* scroll = dynamic_cast<ScrollArea*>(n.widget)) result["scrollOffset"] = scroll->offset();
    // A selection changes the effect of the next edit even when layout and
    // text are unchanged. Include it in the revision hash without exposing
    // byte offsets (and thus possible text lengths) to redacted clients.
    if (auto* edit = dynamic_cast<LineEdit*>(n.widget); edit && !redact) {
        result["anchor"] = Integer(edit->anchor());
        result["cursor"] = Integer(edit->cursor());
    }
    return result;
}

bool matches(const Object& node, const Object& params) {
    auto role = stringParam(params, "role");
    auto id = stringParam(params, "id", stringParam(params, "semanticId"));
    auto text = stringParam(params, "text");
    if (!role.empty() && lower(role) != lower(stringParam(node, "role"))) return false;
    if (!id.empty() && id != stringParam(node, "semanticId")) return false;
    return stringParam(node, "name").find(text) != View::npos ||
           stringParam(node, "value").find(text) != View::npos;
}

Array query(Widget& root, const Object& params, bool redact) {
    Array results;
    for (const auto& node : tree(root)) {
        auto item = describe(node, redact);
        if (params.empty() || matches(item, params)) results.emplace_back(std::move(item));
    }
    return results;
}

struct Target {
    Widget* widget;
    float x, y;
};

Target locate(Widget& root, const Object& params) {
    View id = stringParam(params, "id", stringParam(params, "semanticId"));
    if (id.empty()) {
        float x = number(field(params, "x")), y = number(field(params, "y"));
        return {root.hitTest(x, y), x, y};
    }
    Target result{};
    for (const auto& node : tree(root)) {
        if (node.id != id) continue;
        if (result.widget) throw Failure{-32003, "AMBIGUOUS_ID"};
        auto b = node.clip;
        float x = coordinate(params, "x", b.x + b.width / 2);
        float y = coordinate(params, "y", b.y + b.height / 2);
        if (!contains(b, x, y)) throw unavailable;
        result = {node.widget, x, y};
    }
    return result;
}

Target actionable(Widget& root, const Object& params, View method) {
    auto target = locate(root, params);
    auto* w = target.widget;
    if (!w || !w->interactive() || !w->within(*root.focusScope())) throw unavailable;
    auto* hit = root.hitTest(target.x, target.y);
    // Wheel events bubble from the content of a targeted scroll viewport.
    if (method == "input.scroll" && dynamic_cast<ScrollArea*>(w) && hit && hit->within(*w))
        return target;
    if (hit != w) throw Failure{-32004, "OCCLUDED"};
    return target;
}

Key keyCode(View name) {
    static constexpr View keys[]{"Unknown", "Escape", "Return", "Tab", "Backspace", "Delete",
                                 "Space", "Left", "Right", "Up", "Down", "Home", "End",
                                 "PageUp", "PageDown", "A", "B", "C", "D", "E", "F", "G", "H",
                                 "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T",
                                 "U", "V", "W", "X", "Y", "Z", "0", "1", "2", "3", "4", "5",
                                 "6", "7", "8", "9", "F1", "F2", "F3", "F4", "F5", "F6", "F7",
                                 "F8", "F9", "F10", "F11", "F12"};
    static_assert(std::size(keys) == size_t(Key::F12) + 1);
    if (name == "Enter") return Key::Return;
    for (size_t i = 1; i < std::size(keys); ++i)
        if (name == keys[i]) return Key(i);
    throw invalid;
}

window::InputEvent keyboard(View method, const Object& params) {
    if (method == "input.type") {
        if (!params.contains("text")) throw invalid;
        return window::TextInputEvent{std::string(stringParam(params, "text"))};
    }
    KeyEvent event;
    event.key = keyCode(stringParam(params, "key"));
    event.pressed = true;
    if (params.contains("mods")) {
        auto* mods = field(params, "mods").getIf<Integer>();
        if (!mods || *mods < 0 || *mods > 15) throw invalid;
        event.mods = std::uint8_t(*mods);
    }
    return event;
}

bool pointer(Widget& root, UiContext& c, Target t, View method, const Object& params) {
    bool drag = method == "input.drag";
    float x = drag ? number(field(params, "toX")) : t.x;
    float y = drag ? number(field(params, "toY")) : t.y;
    if (!c.dispatch(root, PointerButtonEvent{t.x, t.y, MouseButton::Left, true})) return false;
    if (drag) c.dispatch(root, PointerMoveEvent{x, y});
    c.dispatch(root, PointerButtonEvent{x, y, MouseButton::Left, false});
    return true;
}

bool invoke(Widget& root, UiContext& c, Target t, const Object& params) {
    auto action = stringParam(params, "action", "click");
    if (action == "focus") {
        c.focus(t.widget);
        return c.focused() == t.widget;
    }
    if (action != "click" && action != "activate" && action != "press") throw invalid;
    return pointer(root, c, t, "input.click", params);
}

void act(Widget& root, UiContext& c, View method, const Object& params) {
    auto t = actionable(root, params, method);
    bool used;
    if (method == "input.type" || method == "input.key") {
        auto event = keyboard(method, params);
        c.focus(t.widget);
        if (c.focused() != t.widget) throw unavailable;
        used = c.dispatch(root, event);
    } else if (method == "node.invoke") {
        used = invoke(root, c, t, params);
    } else if (method == "input.scroll") {
        used = c.dispatch(root, ScrollEvent{t.x, t.y, coordinate(params, "deltaX", 0),
                                           number(field(params, "deltaY"))});
    } else {
        used = pointer(root, c, t, method, params);
    }
    if (!used) throw Failure{-32005, "UNHANDLED"};
}

bool isAction(View method) {
    static constexpr View methods[]{"input.click", "input.drag", "input.type", "input.key",
                                    "input.scroll", "node.invoke"};
    return std::find(std::begin(methods), std::end(methods), method) != std::end(methods);
}

void checkRevision(const Object& params, Integer revision) {
    if (!params.contains("expectRevision")) return;
    auto* expected = field(params, "expectRevision").getIf<Integer>();
    if (!expected) throw invalid;
    if (*expected != revision) throw Failure{-32001, "STALE"};
}

std::filesystem::path screenshotPath(const Object& params) {
    auto path = stringParam(params, "path");
    if (path.empty() || path.find('\0') != View::npos) throw invalid;
    return std::filesystem::path(path);
}

// Include delayed callbacks (e.g. debounced edits) in a 256 ms virtual idle
// window. Bound both immediate work and animations to avoid hanging the client.
bool drain(HeadlessEventLoop& loop) {
    unsigned quiet = 0;
    for (unsigned tick = 0; tick < 240; ++tick) {
        if (loop.runOnce()) {
            quiet = 0;
            continue;
        }
        loop.advance(Clock::Time(16));
        if (loop.runOnce()) quiet = 0;
        else if (++quiet == 16) return true;
    }
    return false;
}
} // namespace

AgentBridge::AgentBridge(ui::Widget& root, ui::UiContext& context, unsigned width, unsigned height,
                         bool redactValues)
    : root_(root), context_(context), redact_(redactValues) {
    if (!pixels_.resize(width, height, gfx::FramebufferFormat::RGBA8))
        throw std::invalid_argument("Invalid agent viewport");
}

void AgentBridge::refresh(bool acted) {
    context_.RenderFrame(root_, frame_, float(pixels_.width()), float(pixels_.height()));
    // UiContext tracks geometry. Include focus, selection, text and scroll
    // changes too, even when their values are hidden from the client.
    auto state = core::sha256(Json(query(root_, {}, false)).serialize());
    if (acted || lastLayout_ != context_.layoutRevision || state != lastState_) ++revision_;
    lastState_ = std::move(state);
    lastLayout_ = context_.layoutRevision;
}

bool AgentBridge::settle() {
    auto* loop = dynamic_cast<HeadlessEventLoop*>(context_.loop);
    // Layout and paint can themselves post work. Never return a digest for
    // a frame invalidated by a callback, or spin forever on repeated posts.
    for (unsigned pass = 0; pass < 8; ++pass) {
        if (loop && !drain(*loop)) return false;
        refresh();
        if (loop && loop->runOnce()) continue;
        pixels_.render(frame_, context_.glyphs.atlas, context_.sprites.atlas);
        return true;
    }
    return false;
}

bool AgentBridge::screenshot(const std::filesystem::path& path) {
    if (!settle()) return false;
    auto bytes = pixels_.pixels();
    gfx::Image image{pixels_.width(), pixels_.height(), {bytes.begin(), bytes.end()}};
    for (size_t i = 0; i < bytes.size(); i += 4)
        for (size_t j = i; j < i + 3; ++j)
            image.pixels[j] = gfx::Rgba8::divide(bytes[j], bytes[i + 3]);
    auto png = gfx::encodePng(image);
    return !png.empty() && core::AtomicFile::write(path, {reinterpret_cast<const char*>(png.data()), png.size()});
}

AuditReport AgentBridge::audit() {
    refresh();
    auto report = runAudits(root_, context_, frame_);
    if (redact_) {
        for (auto& issue : report.violations) {
            if (sensitive(issue.semanticId)) issue.semanticId = "[redacted]";
            if (sensitive(issue.message)) issue.message = "[redacted]";
        }
    }
    return report;
}

Json AgentBridge::execute(View method, const Object& params) {
    Object result;
    if (method == "tree.query") {
        refresh();
        result["nodes"] = query(root_, params, redact_);
    } else if (isAction(method)) {
        refresh();
        checkRevision(params, revision_);
        act(root_, context_, method, params);
        refresh(true);
    } else if (method == "frame.settle") {
        if (!settle()) throw Failure{-32006, "NOT_SETTLED"};
        result["frameDigest"] = std::to_string(frameDigest());
    } else if (method == "frame.screenshot") {
        if (!screenshot(screenshotPath(params))) throw Failure{-32007, "SCREENSHOT_FAILED"};
        result["frameDigest"] = std::to_string(frameDigest());
    } else if (method == "audit.run") {
        auto report = audit().toJson();
        result = std::move(*report.getIf<Object>());
    } else {
        throw Failure{-32601, "Method not found"};
    }
    result["layoutRevision"] = revision_;
    result["revision"] = revision_;
    return result;
}

namespace {
bool validRequest(const Object& request, const Json& id) {
    if (field(request, "jsonrpc") != Json("2.0")) return false;
    if (!field(request, "method").getIf<std::string>()) return false;
    return id.type() == Json::Type::Null || id.getIf<Integer>() || id.getIf<double>() ||
           id.getIf<std::string>();
}
} // namespace

Json AgentBridge::single(const Json& request) {
    auto* obj = request.getIf<Object>();
    constexpr Failure bad{-32600, "Invalid Request"};
    if (!obj) return error(nullptr, bad);
    auto& id = field(*obj, "id");
    if (!validRequest(*obj, id)) return error(nullptr, bad);
    Json reply;
    try {
        auto* params = field(*obj, "params").getIf<Object>();
        if (!params && obj->contains("params")) throw invalid;
        auto result = execute(stringParam(*obj, "method"), params ? *params : Object{});
        reply = Object{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
    } catch (Failure failure) {
        reply = error(id, failure, revision_);
    } catch (const std::exception&) {
        reply = error(id, {-32603, "Internal error"}, revision_);
    }
    return obj->contains("id") ? reply : Json{};
}

Json AgentBridge::handleRequest(const Json& request) {
    auto* batch = request.getIf<Array>();
    if (!batch || batch->empty()) return single(request);
    Array replies;
    for (auto& item : *batch) {
        auto reply = single(item);
        if (reply.type() != Json::Type::Null) replies.push_back(std::move(reply));
    }
    return replies.empty() ? Json{} : Json(std::move(replies));
}

std::string AgentBridge::line(View input) {
    auto request = Json::parse(input);
    if (!request) return error(nullptr, {-32700, "Parse error"}).serialize();
    auto reply = handleRequest(*request);
    return reply.type() == Json::Type::Null ? std::string{} : reply.serialize();
}

void AgentBridge::serveStdio(std::istream& input, std::ostream& output) {
    std::string request;
    while (std::getline(input, request)) {
        auto response = line(request);
        if (!response.empty()) output << response << '\n' << std::flush;
    }
}

bool AgentBridge::startSocket(const std::filesystem::path& endpoint, std::string* error) {
    return server_.listen(endpoint, core::Framing::Newline, error);
}

bool AgentBridge::serveConnection(int timeoutMs) {
    auto peer = server_.accept(timeoutMs);
    if (!peer) return false;
    while (auto request = peer->receive(timeoutMs)) {
        auto response = line(*request);
        if (!response.empty() && !peer->send(response, timeoutMs)) return false;
    }
    return true;
}
} // namespace nuski::agent
