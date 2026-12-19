#include <nuski/agent/agent_bridge.h>
#include <nuski/core/fs.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <istream>
#include <ostream>
#include <streambuf>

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

Integer intParam(const Object& params, const char* name, Integer minVal, Integer maxVal, Integer fallback) {
    if (!params.contains(name)) return fallback;
    auto* v = field(params, name).getIf<Integer>();
    if (!v || *v < minVal || *v > maxVal) throw invalid;
    return *v;
}

Integer requiredIntParam(const Object& params, const char* name, Integer minVal, Integer maxVal) {
    if (!params.contains(name)) throw invalid;
    return intParam(params, name, minVal, maxVal, minVal);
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
                                  "Dialog", "NavItem", "Slider", "ProgressBar", "TabList",
                                  "Tab", "Splitter", "Image", "Alert", "Table", "TableRow",
                                  "TableCell", "Tree", "TreeItem", "MenuBar", "ToolBar",
                                  "StatusBar", "SpinBox", "Breadcrumb", "RichText"};
    static_assert(std::size(roles) == static_cast<size_t>(SemanticRole::RichText) + 1);
    return roles[static_cast<size_t>(role)];
}

View a11yKindName(A11yUpdateKind kind) {
    static constexpr View kinds[]{"Created",      "Removed",       "NameChanged",  "ValueChanged",
                                  "StateChanged", "BoundsChanged", "FocusChanged", "Announcement"};
    static_assert(std::size(kinds) == static_cast<size_t>(A11yUpdateKind::Announcement) + 1);
    return kinds[static_cast<size_t>(kind)];
}

Theme parseTheme(View name) {
    static constexpr View names[]{"System", "Midnight", "Graphite", "Nord", "SolarizedDark",
                                  "Daylight", "Paper", "Sage", "Amber"};
    static_assert(std::size(names) == static_cast<size_t>(Theme::Amber) + 1);
    auto wanted = lower(name);
    for (size_t i = 0; i < std::size(names); ++i)
        if (lower(names[i]) == wanted) return Theme(i);
    throw invalid;
}

MouseButton parseButton(const Object& params) {
    auto name = lower(stringParam(params, "button", "left"));
    if (name == "left") return MouseButton::Left;
    if (name == "right") return MouseButton::Right;
    if (name == "middle") return MouseButton::Middle;
    throw invalid;
}

std::uint8_t parseMods(const Object& params) {
    return static_cast<std::uint8_t>(intParam(params, "mods", 0, 15, 0));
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
    auto [lo, hi] = list.visibleRange();
    for (size_t i = lo; i < hi; ++i) {
        auto box = list.itemBounds(i);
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
    if (!w.visible || w.isDevToolsOverlay) return;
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

struct StateHash {
    std::uint64_t value{14695981039346656037ull};

    void mixByte(std::uint8_t b) {
        value ^= b;
        value *= 1099511628211ull;
    }
    void mixU64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) mixByte(static_cast<std::uint8_t>(v >> (i * 8)));
    }
    void mixFloat(float f) {
        mixU64(std::bit_cast<std::uint32_t>(f == 0.f ? 0.f : f));
    }
    void mixRect(RectF r) {
        mixFloat(r.x);
        mixFloat(r.y);
        mixFloat(r.width);
        mixFloat(r.height);
    }
    void mixString(View s) {
        mixU64(s.size());
        for (unsigned char c : s) mixByte(c);
    }
    void mixStates(SemanticStates s, bool enabled, bool visible, bool truncated) {
        unsigned bits = (unsigned(enabled) << 0) | (unsigned(s.focusable) << 1) |
                        (unsigned(s.focused) << 2) | (unsigned(s.checked) << 3) |
                        (unsigned(s.selected) << 4) | (unsigned(s.expanded) << 5) |
                        (unsigned(s.pressed) << 6) | (unsigned(visible) << 7) |
                        (unsigned(truncated) << 8);
        mixU64(bits);
    }
};

void hashVirtualList(const VirtualList& list, StateHash& h) {
    h.mixByte(0xfcu);
    auto [lo, hi] = list.visibleRange();
    for (size_t i = lo; i < hi; ++i) {
        auto box = list.itemBounds(i);
        auto clip = box.intersected(list.clippedBounds);
        if (clip.empty()) continue;
        auto state = list.states;
        state.selected = list.currentIndex() == i;
        state.focused &= state.selected;
        const auto& item = list.items()[i];
        h.mixU64(i);
        h.mixString(item.key);
        h.mixString(item.title);
        h.mixStates(state, list.interactive(), true, false);
        h.mixRect(box);
        h.mixRect(clip);
    }
    h.mixByte(0xfdu);
}

void hashDataView(const Widget& w, StateHash& h) {
    if (auto* table = dynamic_cast<const TableView*>(&w)) {
        h.mixU64(table->modelRevision());
        h.mixFloat(table->scrollX());
        h.mixFloat(table->scrollY());
        h.mixU64(table->selectedRow());
        h.mixU64(table->sortColumn());
        h.mixU64(static_cast<std::uint64_t>(table->sortOrder()));
        h.mixU64(table->columns().size());
        for (const auto& col : table->columns()) {
            h.mixString(col.key);
            h.mixFloat(col.width);
        }
    } else if (auto* tree = dynamic_cast<const TreeView*>(&w)) {
        h.mixU64(tree->modelRevision());
        h.mixFloat(tree->scrollY());
        h.mixString(tree->selectedId());
        h.mixU64(tree->visibleRowCount());
    }
}

void hashWidget(const Widget& w, size_t index, StateHash& h) {
    if (!w.visible || w.isDevToolsOverlay) return;
    h.mixByte(0xfeu);
    h.mixU64(index);
    h.mixString(w.semanticId);
    h.mixU64(static_cast<std::uint64_t>(w.role));
    h.mixString(w.accessibleName);
    h.mixString(w.value);
    h.mixStates(w.states, w.interactive(), !w.clippedBounds.empty(), w.textTruncated);
    h.mixRect(w.bounds);
    h.mixRect(w.clippedBounds);
    if (auto* scroll = dynamic_cast<const ScrollArea*>(&w)) h.mixFloat(scroll->offset());
    if (auto* edit = dynamic_cast<const LineEdit*>(&w)) {
        h.mixU64(edit->anchor());
        h.mixU64(edit->cursor());
    }
    if (auto* list = dynamic_cast<const VirtualList*>(&w)) hashVirtualList(*list, h);
    hashDataView(w, h);
    size_t childIndex = 0;
    for (const auto& child : w.children()) hashWidget(*child, childIndex++, h);
    h.mixByte(0xffu);
}

std::uint64_t computeStateHash(const Widget& root, const UiContext& context, unsigned width,
                               unsigned height, float scale) {
    StateHash h;
    h.mixU64(width);
    h.mixU64(height);
    h.mixFloat(scale);
    h.mixU64(context.theme.window.rgba8());
    h.mixU64(context.theme.text.rgba8());
    h.mixU64(context.theme.accent.rgba8());
    h.mixU64(context.focused() ? 1u : 0u);
    hashWidget(root, 0, h);
    return h.value;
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
    // text are unchanged. Include it without exposing byte offsets to redacted clients.
    if (auto* edit = dynamic_cast<LineEdit*>(n.widget); edit && !redact) {
        result["anchor"] = Integer(edit->anchor());
        result["cursor"] = Integer(edit->cursor());
    }
    return result;
}

Object describeA11yUpdate(const A11yUpdate& u, bool redact) {
    View value = redact && !u.value.empty() ? View("[redacted]") : View(u.value);
    View name = (!u.value.empty() && u.name == u.value) ? value : safe(u.name, redact);
    return {{"kind", a11yKindName(u.kind)},
            {"semanticId", safe(u.semanticId, redact)},
            {"role", roleName(u.role)},
            {"name", name},
            {"value", value},
            {"states", states(u.states, !u.clippedBounds.empty())},
            {"bounds", bounds(u.bounds)},
            {"clippedBounds", bounds(u.clippedBounds)},
            {"polite", u.polite}};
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

bool validStateName(View name) {
    static constexpr View names[]{"enabled", "focusable", "focused", "checked",
                                  "selected", "expanded", "pressed", "visible"};
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

Array queryState(Widget& root, const Object& selector, View stateName, bool redact) {
    auto nodes = query(root, selector, redact);
    if (stateName.empty()) return nodes;
    Array filtered;
    std::string key(stateName);
    for (auto& item : nodes) {
        auto* obj = item.getIf<Object>();
        auto* st = obj ? field(*obj, "states").getIf<Object>() : nullptr;
        if (st && field(*st, key.c_str()) == Json(true)) filtered.emplace_back(std::move(item));
    }
    return filtered;
}

const Object& selectorParams(const Object& params) {
    if (!params.contains("selector")) return params;
    auto* nested = field(params, "selector").getIf<Object>();
    if (!nested) throw invalid;
    return *nested;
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
    event.mods = parseMods(params);
    return event;
}

bool click(Widget& root, UiContext& c, Target t, const Object& params) {
    auto btn = parseButton(params);
    auto count = static_cast<std::uint8_t>(intParam(params, "clickCount", 1, 3, 1));
    auto mods = parseMods(params);
    if (!c.dispatch(root, PointerButtonEvent{t.x, t.y, btn, true, mods, count})) return false;
    c.dispatch(root, PointerButtonEvent{t.x, t.y, btn, false, mods, count});
    return true;
}

bool drag(Widget& root, UiContext& c, Target t, const Object& params) {
    float toX = number(field(params, "toX"));
    float toY = number(field(params, "toY"));
    auto steps = static_cast<int>(intParam(params, "steps", 1, 64, 1));
    auto btn = parseButton(params);
    auto mods = parseMods(params);
    if (!c.dispatch(root, PointerButtonEvent{t.x, t.y, btn, true, mods, 1})) return false;
    for (int s = 1; s <= steps; ++s) {
        float frac = float(s) / float(steps);
        float mx = s == steps ? toX : t.x + (toX - t.x) * frac;
        float my = s == steps ? toY : t.y + (toY - t.y) * frac;
        c.dispatch(root, PointerMoveEvent{mx, my, mods});
    }
    c.dispatch(root, PointerButtonEvent{toX, toY, btn, false, mods, 1});
    return true;
}

void hover(Widget& root, UiContext& c, const Object& params) {
    View id = stringParam(params, "id", stringParam(params, "semanticId"));
    auto mods = parseMods(params);
    float x{}, y{};
    if (id.empty()) {
        x = number(field(params, "x"));
        y = number(field(params, "y"));
    } else {
        auto t = actionable(root, params, "input.hover");
        x = t.x;
        y = t.y;
    }
    c.dispatch(root, PointerMoveEvent{x, y, mods});
}

bool invoke(Widget& root, UiContext& c, Target t, const Object& params) {
    auto action = stringParam(params, "action", "click");
    if (action == "focus") {
        c.focus(t.widget);
        return c.focused() == t.widget;
    }
    if (action != "click" && action != "activate" && action != "press") throw invalid;
    return click(root, c, t, params);
}

bool dispatchKeyboard(Widget& root, UiContext& c, Target t, View method, const Object& params) {
    auto event = keyboard(method, params);
    c.focus(t.widget);
    if (c.focused() != t.widget) throw unavailable;
    return c.dispatch(root, event);
}

void act(Widget& root, UiContext& c, View method, const Object& params) {
    if (method == "input.hover") {
        hover(root, c, params);
        return;
    }
    auto t = actionable(root, params, method);
    bool used{};
    if (method == "input.type" || method == "input.key")
        used = dispatchKeyboard(root, c, t, method, params);
    else if (method == "node.invoke")
        used = invoke(root, c, t, params);
    else if (method == "input.scroll")
        used = c.dispatch(root, ScrollEvent{t.x, t.y, coordinate(params, "deltaX", 0),
                                           number(field(params, "deltaY"))});
    else if (method == "input.drag")
        used = drag(root, c, t, params);
    else
        used = click(root, c, t, params);
    if (!used) throw Failure{-32005, "UNHANDLED"};
}

bool isAction(View method) {
    static constexpr View methods[]{"input.click", "input.drag", "input.hover", "input.type",
                                    "input.key", "input.scroll", "node.invoke"};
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

void drainReady(HeadlessEventLoop& loop, int maxPasses = 1024) {
    for (int i = 0; i < maxPasses && loop.runOnce(); ++i) {}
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

enum class LineStatus { Ok, TooLong, Eof };

void discardLine(std::streambuf& sb) {
    using Traits = std::istream::traits_type;
    for (int c = sb.sbumpc(); c != Traits::eof() && c != '\n'; c = sb.sbumpc()) {}
}

LineStatus readBoundedLine(std::istream& input, std::string& out, size_t maxBytes) {
    out.clear();
    auto* sb = input.rdbuf();
    if (!input || !sb) return LineStatus::Eof;
    using Traits = std::istream::traits_type;
    for (int c = sb->sbumpc(); c != Traits::eof(); c = sb->sbumpc()) {
        if (c == '\n') return LineStatus::Ok;
        if (out.size() >= maxBytes) {
            discardLine(*sb);
            out.clear();
            return LineStatus::TooLong;
        }
        out.push_back(static_cast<char>(c));
    }
    return out.empty() ? LineStatus::Eof : LineStatus::Ok;
}
unsigned physicalDim(unsigned logical, float scale) {
    double p = std::round(double(logical) * scale);
    if (!std::isfinite(p) || p < 1 || p > 65535) return 0;
    return static_cast<unsigned>(p);
}
void redactReport(AuditReport& report) {
    for (auto& issue : report.violations) {
        if (sensitive(issue.semanticId)) issue.semanticId = "[redacted]";
        if (sensitive(issue.message)) issue.message = "[redacted]";
    }
}

double elapsedUs(std::chrono::steady_clock::time_point start) {
    using Micros = std::chrono::duration<double, std::micro>;
    return Micros(std::chrono::steady_clock::now() - start).count();
}
} // namespace

AgentBridge::AgentBridge(ui::Widget& root, ui::UiContext& context, unsigned width, unsigned height,
                         bool redactValues)
    : root_(root), context_(context), redact_(redactValues) {
    if (!configureViewport(width, height, 1.0f))
        throw std::invalid_argument("Invalid agent viewport");
}

AgentBridge::~AgentBridge() {
    if (a11yObserver_) {
        context_.removeAccessibilityObserver(a11yObserver_.get());
    }
}

bool AgentBridge::configureViewport(unsigned width, unsigned height, float scale) {
    if (!std::isfinite(scale) || scale <= 0.f || scale > 8.f) return false;
    unsigned pw = physicalDim(width, scale), ph = physicalDim(height, scale);
    if (width == 0 || height == 0 || !pixels_.resize(pw, ph, gfx::FramebufferFormat::RGBA8)) return false;
    width_ = width;
    height_ = height;
    scale_ = scale;
    return true;
}

void AgentBridge::refresh(bool acted) {
    const auto renderStart = std::chrono::steady_clock::now();
    context_.RenderFrame(root_, frame_, float(width_), float(height_), scale_);
    const double renderUs = elapsedUs(renderStart);
    frameStats_.layoutUs = renderUs * 0.5;
    frameStats_.paintUs = renderUs * 0.5;
    frameStats_.presentUs = 0.0;
    frameStats_.primCount = static_cast<std::uint32_t>(frame_.prims().size());
    frameStats_.retainedHits = context_.retainedHits;
    frameStats_.dirtyTiles = 0;
    // UiContext tracks geometry. Include focus, selection, text, scroll,
    // scale and viewport changes via a zero-allocation streaming FNV-1a hash.
    auto state = computeStateHash(root_, context_, width_, height_, scale_);
    if (acted || !hasState_ || lastLayout_ != context_.layoutRevision || state != lastState_) ++revision_;
    lastState_ = state;
    hasState_ = true;
    lastLayout_ = context_.layoutRevision;
}

void AgentBridge::presentFrame() {
    const auto presentStart = std::chrono::steady_clock::now();
    pixels_.render(frame_, context_.glyphs.atlas, context_.sprites.atlas);
    frameStats_.presentUs = elapsedUs(presentStart);
    frameStats_.dirtyTiles = static_cast<std::uint32_t>(pixels_.damagedRects().size());
}

bool AgentBridge::settle() {
    auto* loop = dynamic_cast<HeadlessEventLoop*>(context_.loop);
    // Layout and paint can themselves post work. Never return a digest for
    // a frame invalidated by a callback, or spin forever on repeated posts.
    for (unsigned pass = 0; pass < 8; ++pass) {
        if (loop && !drain(*loop)) return false;
        refresh();
        if (loop && loop->runOnce()) continue;
        presentFrame();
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
    const auto missingBefore = context_.glyphs.missingGlyphs;
    refresh();
    const auto missingAfter = context_.glyphs.missingGlyphs;
    struct RestoreMissing {
        std::uint64_t& counter;
        std::uint64_t value;
        ~RestoreMissing() { counter = value; }
    } restore{context_.glyphs.missingGlyphs, missingAfter};
    context_.glyphs.missingGlyphs = missingAfter - missingBefore;
    auto report = runAudits(root_, context_, frame_);
    if (redact_) redactReport(report);
    return report;
}

AuditReport AgentBridge::auditPassive() const {
    auto snapshot = context_.semanticSnapshot();
    const ui::SemanticSnapshot empty{};
    auto report = agent::auditPassive(frame_, snapshot ? *snapshot : empty,
                                      pixels_.pixels(), pixels_.width(), pixels_.height(),
                                      &context_);
    if (redact_) redactReport(report);
    return report;
}

Object AgentBridge::cmdTreeQuery(const Object& params) {
    refresh();
    return {{"nodes", query(root_, params, redact_)}};
}

Object AgentBridge::cmdFrameSettle(const Object&) {
    if (!settle()) throw Failure{-32006, "NOT_SETTLED"};
    return {{"frameDigest", std::to_string(frameDigest())}};
}

Object AgentBridge::cmdFrameScreenshot(const Object& params) {
    if (!screenshot(screenshotPath(params))) throw Failure{-32007, "SCREENSHOT_FAILED"};
    return {{"frameDigest", std::to_string(frameDigest())}};
}

Object AgentBridge::cmdAuditRun(const Object&) {
    auto report = audit().toJson();
    return std::move(*report.getIf<Object>());
}

Object AgentBridge::cmdAuditPassive(const Object&) {
    auto report = auditPassive().toJson();
    return std::move(*report.getIf<Object>());
}

Object AgentBridge::cmdViewConfigure(const Object& params) {
    auto nextW = static_cast<unsigned>(intParam(params, "width", 1, 16384, Integer(width_)));
    auto nextH = static_cast<unsigned>(intParam(params, "height", 1, 16384, Integer(height_)));
    float nextScale = params.contains("scale") ? number(field(params, "scale")) : scale_;
    std::optional<Theme> nextTheme;
    if (params.contains("theme")) nextTheme = parseTheme(stringParam(params, "theme"));
    if (!configureViewport(nextW, nextH, nextScale)) throw invalid;
    if (nextTheme) context_.theme = themeTokens(*nextTheme);
    refresh(true);
    return {{"width", Integer(width_)},
            {"height", Integer(height_)},
            {"scale", double(scale_)},
            {"physicalWidth", Integer(pixels_.width())},
            {"physicalHeight", Integer(pixels_.height())}};
}

Object AgentBridge::cmdClockAdvance(const Object& params) {
    auto ms = requiredIntParam(params, "ms", 0, 86400000);
    auto* loop = dynamic_cast<HeadlessEventLoop*>(context_.loop);
    if (!loop) throw unavailable;
    loop->advance(Clock::Time(ms));
    drainReady(*loop);
    refresh();
    return {{"advancedMs", ms}};
}

Object AgentBridge::cmdWaitFor(const Object& params) {
    const auto& selector = selectorParams(params);
    auto stateName = stringParam(params, "state");
    if (!stateName.empty() && !validStateName(stateName)) throw invalid;
    auto timeoutMs = intParam(params, "timeoutMs", 0, 600000, 1000);
    auto* loop = dynamic_cast<HeadlessEventLoop*>(context_.loop);
    Integer elapsed = 0;
    while (true) {
        if (loop) drainReady(*loop, 64);
        refresh();
        if (auto found = queryState(root_, selector, stateName, redact_); !found.empty())
            return {{"matched", true}, {"elapsedMs", elapsed}, {"nodes", std::move(found)}};
        if (!loop || elapsed >= timeoutMs) throw Failure{-32008, "TIMEOUT"};
        Integer step = std::min<Integer>(16, timeoutMs - elapsed);
        loop->advance(Clock::Time(step));
        elapsed += step;
    }
}

Object AgentBridge::cmdPerfCounters(const Object&) {
    refresh();
    presentFrame();
    return {{"primCount", Integer(frameStats_.primCount)},
            {"clipCount", Integer(frame_.clips().size())},
            {"maskAtlasPages", Integer(context_.glyphs.atlas.pageCount())},
            {"spriteAtlasPages", Integer(context_.sprites.atlas.pageCount())},
            {"missingGlyphs", Integer(context_.glyphs.missingGlyphs)},
            {"retainedHits", Integer(frameStats_.retainedHits)},
            {"dirtyTiles", Integer(frameStats_.dirtyTiles)},
            {"layoutUs", frameStats_.layoutUs},
            {"paintUs", frameStats_.paintUs},
            {"presentUs", frameStats_.presentUs}};
}

Object AgentBridge::cmdA11yPollUpdates(const Object&) {
    if (!a11yObserver_) {
        a11yObserver_ = std::make_unique<ui::BufferedA11yObserver>();
        context_.addAccessibilityObserver(a11yObserver_.get());
    }
    refresh();
    const bool overflowed = a11yObserver_->takeOverflowed();
    Array updates;
    for (const auto& item : a11yObserver_->drain()) {
        updates.emplace_back(describeA11yUpdate(item, redact_));
    }
    return {{"updates", std::move(updates)}, {"overflowed", overflowed}};
}

Object AgentBridge::executeAction(View method, const Object& params) {
    refresh();
    checkRevision(params, revision_);
    act(root_, context_, method, params);
    refresh(true);
    return {};
}

Object AgentBridge::executeCommand(View method, const Object& params) {
    using Handler = Object (AgentBridge::*)(const Object&);
    static constexpr std::pair<View, Handler> table[]{
        {"tree.query", &AgentBridge::cmdTreeQuery},
        {"frame.settle", &AgentBridge::cmdFrameSettle},
        {"frame.screenshot", &AgentBridge::cmdFrameScreenshot},
        {"audit.run", &AgentBridge::cmdAuditRun},
        {"audit.passive", &AgentBridge::cmdAuditPassive},
        {"view.configure", &AgentBridge::cmdViewConfigure},
        {"clock.advance", &AgentBridge::cmdClockAdvance},
        {"wait.for", &AgentBridge::cmdWaitFor},
        {"perf.counters", &AgentBridge::cmdPerfCounters},
        {"a11y.pollUpdates", &AgentBridge::cmdA11yPollUpdates},
    };
    for (auto [name, fn] : table)
        if (name == method) return (this->*fn)(params);
    throw Failure{-32601, "Method not found"};
}

Json AgentBridge::execute(View method, const Object& params) {
    Object result = isAction(method) ? executeAction(method, params) : executeCommand(method, params);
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
    while (true) {
        auto status = readBoundedLine(input, request, core::LocalSocket::maxMessageBytes);
        if (status == LineStatus::Eof) break;
        auto response = status == LineStatus::TooLong
                            ? error(nullptr, {-32600, "Invalid Request"}, revision_).serialize()
                            : line(request);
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
