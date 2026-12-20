// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/visual_diff.h>
#include <nuski/core/fs.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <istream>
#include <ostream>
#include <streambuf>
#include <system_error>
#include <unordered_set>

namespace nuski::agent {
namespace detail::bridge {
using namespace ui;
constexpr Failure unavailable{-32002, "NOT_ACTIONABLE"};

constexpr std::uint64_t kMaxFramebufferPixels = 16ull * 1024ull * 1024ull;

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

View stringParam(const Object& params, const char* name, View fallback) {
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

bool isPasswordWidget(const Widget& w) {
    if (w.isPasswordProtected()) return true;
    auto info = w.semanticTextInfo();
    return info && info->password;
}

void rememberPasswordSecret(std::vector<std::string>& observed, const std::string& secret) {
    constexpr std::size_t maxSecrets = 64;
    if (std::ranges::find(observed, secret) != observed.end()) return;
    if (observed.size() == maxSecrets) observed.erase(observed.begin());
    observed.push_back(secret);
}

void observePasswordSecrets(const Widget& w, std::vector<std::string>& observed,
                            std::vector<std::string>* live = nullptr) {
    if (w.isDevToolsOverlay) return;
    if (!w.value.empty() && isPasswordWidget(w)) {
        rememberPasswordSecret(observed, w.value);
        if (live) live->push_back(w.value);
    }
    for (const auto& child : w.children()) observePasswordSecrets(*child, observed, live);
}

void collectPasswordIdsRec(const Widget& w, const std::string& parent, size_t index,
                           std::unordered_set<std::string>& ids) {
    if (!w.visible || w.isDevToolsOverlay) return;
    const auto id = w.semanticId.empty() ? parent + "/@" + std::to_string(index)
                                         : std::string(w.semanticId);
    if (isPasswordWidget(w)) ids.insert(id);
    size_t childIndex = 0;
    for (const auto& child : w.children()) collectPasswordIdsRec(*child, id, childIndex++, ids);
}

void rememberPasswordIds(const SemanticSnapshot& snapshot, std::unordered_set<std::string>& ids) {
    for (const auto& node : snapshot.nodes) {
        if (node.text && node.text->password && !node.semanticId.empty())
            ids.insert(node.semanticId);
    }
}

bool containsAnySecret(View text, const std::vector<std::string>& secrets) {
    for (const auto& secret : secrets) {
        if (!secret.empty() && text.find(secret) != View::npos) return true;
    }
    return false;
}

void redactString(std::string& text, bool redactSensitive,
                  const std::vector<std::string>& secrets) {
    if (containsAnySecret(text, secrets)) {
        text = "[redacted]";
        return;
    }
    if (redactSensitive && sensitive(text)) text = "[redacted]";
}

void redactJson(Json& value, bool redactSensitive, const std::vector<std::string>& secrets,
                bool maskAll = false) {
    if (auto* text = value.getIf<std::string>()) {
        if (maskAll) *text = "[redacted]";
        else redactString(*text, redactSensitive, secrets);
    } else if (auto* arr = value.getIf<Array>()) {
        for (auto& item : *arr) redactJson(item, redactSensitive, secrets, maskAll);
    } else if (auto* obj = value.getIf<Object>()) {
        for (auto& [key, item] : *obj) redactJson(item, redactSensitive, secrets, maskAll);
    }
}

Json detailedError(const Json& id, DetailedFailure failure, Integer revision, bool redact,
                   const std::vector<std::string>& secrets) {
    Json dataVal(std::move(failure.details));
    redactJson(dataVal, redact, secrets);
    auto& data = *dataVal.getIf<Object>();
    data["layoutRevision"] = revision;
    Object detail{{"code", failure.code}, {"message", failure.message}, {"data", std::move(data)}};
    return Object{{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(detail)}};
}

View safe(View text, bool redact) {
    return redact && sensitive(text) ? View("[redacted]") : text;
}

std::string describeNodeValue(View raw, bool redact, const std::vector<std::string>& secrets) {
    std::string out = redact && !raw.empty() ? std::string("[redacted]") : std::string(raw);
    redactString(out, redact, secrets);
    return out;
}

std::string describeNodeName(View rawName, View rawValue, bool redact, bool password,
                             const std::vector<std::string>& secrets) {
    if (password) {
        std::string out = rawName == rawValue ? std::string{} : std::string(safe(rawName, redact));
        redactString(out, redact, secrets);
        return out;
    }
    View value = redact && !rawValue.empty() ? View("[redacted]") : rawValue;
    std::string out = std::string(rawName == rawValue ? value : safe(rawName, redact));
    redactString(out, redact, secrets);
    return out;
}

Object describe(const Node& n, bool redact, const std::vector<std::string>& secrets) {
    const bool password = isPasswordWidget(*n.widget);
    auto state = n.state;
    state.enabled = n.widget->interactive();
    std::string id(safe(n.id, redact));
    std::string parent(safe(n.parent, redact));
    redactString(id, redact, secrets);
    redactString(parent, redact, secrets);
    Object result{{"semanticId", std::move(id)},
                  {"parentId", std::move(parent)},
                  {"role", roleName(n.role)},
                  {"name", describeNodeName(n.name, n.value, redact, password, secrets)},
                  {"states", states(state, !n.clip.empty())},
                  {"bounds", bounds(n.box)},
                  {"clippedBounds", bounds(n.clip)},
                  {"textTruncated", n.truncated}};
    if (!password) result["value"] = describeNodeValue(n.value, redact, secrets);
    if (auto* scroll = dynamic_cast<ScrollArea*>(n.widget)) result["scrollOffset"] = scroll->offset();
    // A selection changes the effect of the next edit even when layout and
    // text are unchanged. Include it without exposing byte offsets to redacted clients
    // or password widgets.
    if (auto* edit = dynamic_cast<LineEdit*>(n.widget); edit && !redact && !password) {
        result["anchor"] = Integer(edit->anchor());
        result["cursor"] = Integer(edit->cursor());
    }
    return result;
}

Object describeA11yUpdate(const A11yUpdate& u, bool redact, bool password,
                          const std::vector<std::string>& secrets) {
    std::string id(safe(u.semanticId, redact));
    redactString(id, redact, secrets);
    std::string name =
        (!u.value.empty() && u.name == u.value)
            ? (password ? std::string{} : describeNodeValue(u.value, redact, secrets))
            : std::string(safe(u.name, redact));
    redactString(name, redact, secrets);
    Object result{{"kind", a11yKindName(u.kind)},
                  {"semanticId", std::move(id)},
                  {"role", roleName(u.role)},
                  {"name", std::move(name)},
                  {"states", states(u.states, !u.clippedBounds.empty())},
                  {"bounds", bounds(u.bounds)},
                  {"clippedBounds", bounds(u.clippedBounds)},
                  {"polite", u.polite}};
    if (!password) result["value"] = describeNodeValue(u.value, redact, secrets);
    return result;
}

bool matches(const Object& node, const Object& params) {
    auto role = stringParam(params, "role");
    auto id = stringParam(params, "id", stringParam(params, "semanticId"));
    auto name = stringParam(params, "name");
    auto text = stringParam(params, "text");
    if (!role.empty() && lower(role) != lower(stringParam(node, "role"))) return false;
    if (!id.empty() && id != stringParam(node, "semanticId")) return false;
    if (!name.empty() && name != stringParam(node, "name")) return false;
    return stringParam(node, "name").find(text) != View::npos ||
           stringParam(node, "value").find(text) != View::npos;
}

Array query(Widget& root, const Object& params, bool redact,
            const std::vector<std::string>& secrets) {
    Array results;
    for (const auto& node : tree(root)) {
        auto item = describe(node, redact, secrets);
        if (params.empty() || matches(item, params)) results.emplace_back(std::move(item));
    }
    return results;
}

bool validStateName(View name) {
    static constexpr View names[]{"enabled", "disabled", "focusable", "focused", "checked",
                                  "selected", "expanded", "pressed", "visible"};
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

void filterWaitNodes(Array& nodes, View stateName) {
    if (stateName.empty()) return;
    const bool disabled = stateName == "disabled";
    const std::string key(disabled ? "enabled" : stateName);
    std::erase_if(nodes, [&](const Json& item) {
        auto* obj = item.getIf<Object>();
        auto* st = obj ? field(*obj, "states").getIf<Object>() : nullptr;
        return !st || field(*st, key.c_str()) != Json(!disabled);
    });
}

void validateWaitFields(const Object& fields) {
    static constexpr View keys[]{"semanticId", "id", "role", "name", "text"};
    if (fields.empty() || (fields.contains("id") && fields.contains("semanticId"))) throw invalid;
    for (const auto& [key, value] : fields) {
        if (std::ranges::find(keys, key) == std::end(keys)) throw invalid;
        auto* text = value.getIf<std::string>();
        if (!text || text->find_first_not_of(" \t\r\n") == View::npos) throw invalid;
    }
}

Object waitSelector(const Object& params) {
    if (params.contains("state") && !validStateName(stringParam(params, "state"))) throw invalid;
    Object selector = params;
    selector.erase("state");
    selector.erase("timeoutMs");
    if (auto nested = selector.extract("selector")) {
        auto* fields = nested.mapped().getIf<Object>();
        if (!fields || !selector.empty()) throw invalid;
        selector = std::move(*fields);
    }
    validateWaitFields(selector);
    return selector;
}

struct Target {
    Widget* widget;
    float x, y;
};

bool boolParam(const Object& params, const char* name, bool fallback) {
    if (!params.contains(name)) return fallback;
    auto* v = field(params, name).getIf<bool>();
    if (!v) throw invalid;
    return *v;
}

bool wantDiagnostics(const Object& params) {
    return boolParam(params, "diagnostics", false);
}

Object widgetSummary(const Widget& w, View fallbackId = {}) {
    const auto id = w.semanticId.empty() ? std::string(fallbackId) : std::string(w.semanticId);
    return Object{
        {"nodeId", std::to_string(w.nodeId())},
        {"semanticId", id},
        {"role", roleName(w.role)},
        {"bounds", bounds(w.clippedBounds)},
    };
}

[[noreturn]] void throwNotActionable(bool diag, const char* reason) {
    if (!diag) throw unavailable;
    throw DetailedFailure{-32002, "NOT_ACTIONABLE", Object{{"reason", reason}}};
}

[[noreturn]] void throwAmbiguous(const std::vector<Node>& nodes, View id, bool diag) {
    if (!diag) throw Failure{-32003, "AMBIGUOUS_ID"};
    Array matches;
    for (const auto& node : nodes) {
        if (node.id != id) continue;
        matches.emplace_back(widgetSummary(*node.widget, node.id));
        if (matches.size() >= 8) break;
    }
    throw DetailedFailure{-32003, "AMBIGUOUS_ID", Object{{"matches", std::move(matches)}}};
}

[[noreturn]] void throwOccluded(const Widget* hit, float x, float y, bool diag) {
    if (!diag) throw Failure{-32004, "OCCLUDED"};
    Object details{{"probedPoint", Object{{"x", double(x)}, {"y", double(y)}}}};
    if (hit) details["occludedBy"] = widgetSummary(*hit);
    throw DetailedFailure{-32004, "OCCLUDED", std::move(details)};
}

Target locate(Widget& root, const Object& params, bool diag) {
    View id = stringParam(params, "id", stringParam(params, "semanticId"));
    if (id.empty()) {
        float x = number(field(params, "x")), y = number(field(params, "y"));
        return {root.hitTest(x, y), x, y};
    }
    auto nodes = tree(root);
    Target result{};
    for (const auto& node : nodes) {
        if (node.id != id) continue;
        if (result.widget) throwAmbiguous(nodes, id, diag);
        auto b = node.clip;
        float x = coordinate(params, "x", b.x + b.width / 2);
        float y = coordinate(params, "y", b.y + b.height / 2);
        if (!contains(b, x, y)) throwNotActionable(diag, "outside_clipped_bounds");
        result = {node.widget, x, y};
    }
    return result;
}

Target actionable(Widget& root, const Object& params, View method) {
    const bool diag = wantDiagnostics(params);
    auto target = locate(root, params, diag);
    auto* w = target.widget;
    if (!w) throwNotActionable(diag, "not_found");
    if (!w->interactive()) throwNotActionable(diag, "disabled");
    if (!w->within(*root.focusScope())) throwNotActionable(diag, "outside_focus_scope");
    auto* hit = root.hitTest(target.x, target.y);
    // Wheel events bubble from the content of a targeted scroll viewport.
    if (method == "input.scroll" && dynamic_cast<ScrollArea*>(w) && hit && hit->within(*w))
        return target;
    if (hit != w) throwOccluded(hit, target.x, target.y, diag);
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
    if (c.focused() != t.widget) throwNotActionable(wantDiagnostics(params), "focus_rejected");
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

bool validPhysicalDims(unsigned width, unsigned height, unsigned pw, unsigned ph) noexcept {
    if (width == 0 || height == 0 || pw == 0 || ph == 0) return false;
    return std::uint64_t(pw) * std::uint64_t(ph) <= kMaxFramebufferPixels;
}

bool hasNulChar(const std::filesystem::path& path) noexcept {
    return path.native().find(std::filesystem::path::value_type(0)) !=
           std::filesystem::path::string_type::npos;
}

bool isRelativeSafePath(const std::filesystem::path& rel) {
    if (rel.empty() || hasNulChar(rel)) return false;
    if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) return false;
    for (const auto& part : rel) {
        if (part == "..") return false;
    }
    return true;
}

bool hasSymlinkInSubpath(const std::filesystem::path& base, const std::filesystem::path& rel) {
    std::error_code ec;
    auto current = base;
    for (const auto& part : rel) {
        if (part.empty() || part == ".") continue;
        current /= part;
        const auto status = std::filesystem::symlink_status(current, ec);
        if (ec) {
            if (ec == std::errc::no_such_file_or_directory) {
                ec.clear();
                continue;
            }
            return true;
        }
        if (std::filesystem::is_symlink(status)) return true;
    }
    return false;
}

bool isStrictlyWithin(const std::filesystem::path& base, const std::filesystem::path& target) {
    auto bit = base.begin();
    auto tit = target.begin();
    for (; bit != base.end(); ++bit, ++tit) {
        if (tit == target.end() || *bit != *tit) return false;
    }
    return tit != target.end() && !tit->empty();
}

std::optional<std::filesystem::path> canonicalDir(const std::filesystem::path& dir) {
    std::error_code ec;
    const auto canon = std::filesystem::canonical(dir, ec);
    if (ec || !std::filesystem::is_directory(canon, ec) || ec) return std::nullopt;
    return canon;
}

std::optional<std::filesystem::path> resolveWithinRoot(const std::filesystem::path& root,
                                                       const std::filesystem::path& rel) {
    if (!isRelativeSafePath(rel)) return std::nullopt;
    const auto canonRoot = canonicalDir(root);
    if (!canonRoot || hasSymlinkInSubpath(*canonRoot, rel)) return std::nullopt;
    std::error_code ec;
    const auto resolved = std::filesystem::weakly_canonical(*canonRoot / rel, ec);
    if (ec || !isStrictlyWithin(*canonRoot, resolved)) return std::nullopt;
    if (std::filesystem::is_directory(resolved, ec) && !ec) return std::nullopt;
    return resolved;
}

AuditOptions parseAuditOptions(const Object& params) {
    AuditOptions options;
    options.strictSemanticIds = boolParam(params, "strictSemanticIds", false);
    options.checkDuplicateSemanticIds = boolParam(params, "checkDuplicateSemanticIds", false);
    if (params.contains("minTargetSizePx")) {
        const double v = double(number(field(params, "minTargetSizePx")));
        if (v < 1.0 || v > 512.0) throw invalid;
        options.minTargetSizePx = v;
    }
    return options;
}

void redactViolation(AuditViolation& issue, bool redactSensitive,
                     const std::vector<std::string>& secrets, bool maskAll = false) {
    for (auto* text : {&issue.semanticId, &issue.relatedSemanticId, &issue.message, &issue.hint}) {
        if (maskAll && !text->empty()) *text = "[redacted]";
        else redactString(*text, redactSensitive, secrets);
    }
    for (auto& [key, value] : issue.details)
        redactJson(value, redactSensitive, secrets, maskAll);
}

void redactReport(AuditReport& report, bool redactSensitive,
                  const std::vector<std::string>& secrets) {
    redactString(report.incompleteReason, redactSensitive, secrets);
    for (auto& issue : report.violations) redactViolation(issue, redactSensitive, secrets);
}

double elapsedUs(std::chrono::steady_clock::time_point start) {
    using Micros = std::chrono::duration<double, std::micro>;
    return Micros(std::chrono::steady_clock::now() - start).count();
}
} // namespace detail::bridge

using namespace detail::bridge;

void AgentBridge::setArtifactRoot(std::filesystem::path root) {
    if (root.empty()) {
        artifactRoot_.reset();
    } else {
        artifactRoot_ = std::move(root);
    }
}

std::optional<std::filesystem::path> AgentBridge::resolveArtifactPath(
    const std::filesystem::path& path) const {
    if (path.empty() || hasNulChar(path)) return std::nullopt;
    if (!artifactRoot_) return path;
    return resolveWithinRoot(*artifactRoot_, path);
}

bool AgentBridge::configureViewport(unsigned width, unsigned height, float scale) {
    if (!std::isfinite(scale) || scale <= 0.f || scale > 8.f) return false;
    const unsigned pw = physicalDim(width, scale), ph = physicalDim(height, scale);
    if (!validPhysicalDims(width, height, pw, ph)) return false;
    if (!pixels_.resize(pw, ph, gfx::FramebufferFormat::RGBA8)) return false;
    width_ = width;
    height_ = height;
    scale_ = scale;
    pixelRevision_ = 0;
    return true;
}

std::vector<std::string> AgentBridge::collectSecrets() const {
    // The history limit must never exclude a live password from redaction.
    std::vector<std::string> secrets;
    observePasswordSecrets(root_, observedPasswordSecrets_, &secrets);
    for (const auto& secret : observedPasswordSecrets_) {
        if (std::ranges::find(secrets, secret) == secrets.end()) secrets.push_back(secret);
    }
    return secrets;
}

void AgentBridge::refresh(bool acted) {
    // RenderFrame can replace part of the draw list before a paint callback throws.
    ++drawRevision_;
    committedSnapshot_.reset();
    context_.RenderFrame(root_, frame_, float(width_), float(height_), scale_);
    committedSnapshot_ = context_.semanticSnapshot();
    observePasswordSecrets(root_, observedPasswordSecrets_);
    if (a11yObserver_ && committedSnapshot_)
        rememberPasswordIds(*committedSnapshot_, pendingPasswordIds_);
    frameStats_.layoutUs = context_.lastMeasureArrangeUs;
    frameStats_.paintUs = context_.lastPaintTreeUs;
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
    pixelRevision_ = drawRevision_;
    frameStats_.presentUs = elapsedUs(presentStart);
    frameStats_.dirtyTiles = static_cast<std::uint32_t>(pixels_.damagedRects().size());
}

namespace {
struct HiddenOverlays {
    explicit HiddenOverlays(UiContext& ctx)
        : context(ctx), layout(ctx.layoutRevision), missing(ctx.glyphs.missingGlyphs) {
        if (auto* widget = ctx.focused()) focus = WeakRef<Widget>(*widget);
    }

    UiContext& context;
    std::uint64_t layout, missing;
    WeakRef<Widget> focus;
    std::vector<WeakRef<ui::Widget>> hidden;

    void hide(ui::Widget& widget) {
        if (!widget.visible) return;
        if (widget.isDevToolsOverlay) {
            hidden.emplace_back(widget);
            widget.visible = false;
            return;
        }
        for (auto& child : widget.children()) hide(*child);
    }

    ~HiddenOverlays() {
        for (auto& ref : hidden) ref.invoke([](ui::Widget& widget) { widget.visible = true; });
        if (!focus.invoke([&](Widget& widget) { context.focus(&widget); })) context.focus(nullptr);
        context.layoutRevision = layout;
        context.glyphs.missingGlyphs = missing;
    }
};
} // namespace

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

bool AgentBridge::writeScreenshot(const std::filesystem::path& resolvedPath) {
    if (!settle()) return false;
    auto png = gfx::encodePng(copyUnpremultipliedRgba(pixels_));
    return !png.empty() &&
           core::AtomicFile::write(resolvedPath, {reinterpret_cast<const char*>(png.data()), png.size()});
}

bool AgentBridge::screenshot(const std::filesystem::path& path) {
    auto resolved = resolveArtifactPath(path);
    return resolved && writeScreenshot(*resolved);
}

AuditReport AgentBridge::audit(const AuditOptions& options) {
    const auto missingBefore = context_.glyphs.missingGlyphs;
    refresh();
    const auto missingAfter = context_.glyphs.missingGlyphs;
    struct RestoreMissing {
        std::uint64_t& counter;
        std::uint64_t value;
        ~RestoreMissing() { counter = value; }
    } restore{context_.glyphs.missingGlyphs, missingAfter};
    context_.glyphs.missingGlyphs = missingAfter - missingBefore;
    auto report = runAudits(root_, context_, frame_, options);
    redactReport(report, redact_, collectSecrets());
    return report;
}

AuditReport AgentBridge::audit() {
    return audit(AuditOptions{});
}

AuditReport AgentBridge::auditPassive(const AuditOptions& options) const {
    // Frame semantic IDs and atlas entries belong to the context's latest render.
    if (!committedSnapshot_ || context_.semanticSnapshot() != committedSnapshot_) {
        AuditReport incomplete;
        incomplete.passed = false;
        incomplete.incomplete = true;
        incomplete.incompleteReason = committedSnapshot_ ? "snapshot_generation_mismatch"
                                                         : "no_rendered_frame";
        return incomplete;
    }
    const auto coherentPixels =
        hasCoherentPixels() ? pixels_.pixels() : std::span<const std::uint8_t>{};
    auto report = agent::auditPassive(frame_, *committedSnapshot_, coherentPixels,
                                      pixels_.width(), pixels_.height(), &context_, options);
    redactReport(report, redact_, collectSecrets());
    return report;
}

AuditReport AgentBridge::auditPassive() const {
    return auditPassive(AuditOptions{});
}

Object AgentBridge::cmdSessionHello(const Object&) {
    View clockKind = "none";
    if (dynamic_cast<HeadlessEventLoop*>(context_.loop)) clockKind = "virtual";
    else if (context_.loop) clockKind = "system";
    Array caps{"session.hello",   "tree.query",      "frame.settle",     "frame.screenshot",
               "audit.run",       "audit.passive",   "view.configure",   "clock.advance",
               "wait.for",        "perf.counters",   "a11y.pollUpdates", "input.click",
               "input.drag",      "input.hover",     "input.type",       "input.key",
               "input.scroll",    "node.invoke",     "tree.snapshot",    "tree.diff",
               "node.inspect",    "agent.act",       "frame.capture",    "frame.checkpoint",
               "frame.diff",      "frame.drawDiff",  "audit.sweep"};
    return {
        {"protocolVersion", Integer(2)},
        {"windowGeneration", Integer(static_cast<Integer>(context_.windowGeneration))},
        {"stateRevision", revision_},
        {"snapshotRevision", static_cast<Integer>(snapshotRevision())},
        {"hasCoherentPixels", hasCoherentPixels()},
        {"layoutEpoch", Integer(static_cast<Integer>(context_.layoutEpoch()))},
        {"clock", clockKind},
        {"renderer", "software"},
        {"redaction", Object{{"redactValues", redact_}, {"passwordFloor", true}}},
        {"artifactRootConfigured", artifactRoot_.has_value()},
        {"capabilities", std::move(caps)},
    };
}

Object AgentBridge::cmdTreeQuery(const Object& params) {
    refresh();
    return {{"nodes", query(root_, params, redact_, collectSecrets())}};
}

Object AgentBridge::cmdFrameSettle(const Object&) {
    if (!settle()) throw Failure{-32006, "NOT_SETTLED"};
    return {{"frameDigest", std::to_string(frameDigest())}};
}

Object AgentBridge::cmdFrameScreenshot(const Object& params) {
    auto resolved = resolveArtifactPath(screenshotPath(params));
    if (!resolved) throw invalid;
    if (!writeScreenshot(*resolved)) throw Failure{-32007, "SCREENSHOT_FAILED"};
    return {{"frameDigest", std::to_string(frameDigest())}};
}

Object AgentBridge::cmdAuditRun(const Object& params) {
    auto report = audit(parseAuditOptions(params)).toJson();
    redactJson(report, redact_, collectSecrets());
    return std::move(*report.getIf<Object>());
}

Object AgentBridge::cmdAuditPassive(const Object& params) {
    auto report = auditPassive(parseAuditOptions(params)).toJson();
    redactJson(report, redact_, collectSecrets());
    return std::move(*report.getIf<Object>());
}

Object AgentBridge::cmdViewConfigure(const Object& params) {
    auto nextW = static_cast<unsigned>(intParam(params, "width", 1, 16384, Integer(width_)));
    auto nextH = static_cast<unsigned>(intParam(params, "height", 1, 16384, Integer(height_)));
    float nextScale = params.contains("scale") ? number(field(params, "scale")) : scale_;
    std::optional<Theme> nextTheme;
    if (params.contains("theme")) nextTheme = parseTheme(stringParam(params, "theme"));
    auto direction = stringParam(params, "direction",
                                 context_.baseDirection == LayoutDirection::Rtl ? "rtl" : "ltr");
    if (direction != "ltr" && direction != "rtl") throw invalid;
    bool motion = boolParam(params, "reducedMotion", context_.reducedMotion);
    if (!configureViewport(nextW, nextH, nextScale)) throw invalid;
    context_.baseDirection = direction == "rtl" ? LayoutDirection::Rtl : LayoutDirection::Ltr;
    context_.reducedMotion = motion;
    if (nextTheme) context_.theme = themeTokens(*nextTheme);
    refresh(true);
    return {{"width", Integer(width_)},
            {"height", Integer(height_)},
            {"scale", double(scale_)},
            {"direction", direction}, {"reducedMotion", motion},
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
    const auto selector = waitSelector(params);
    auto stateName = stringParam(params, "state");
    auto timeoutMs = intParam(params, "timeoutMs", 0, 600000, 1000);
    auto* loop = dynamic_cast<HeadlessEventLoop*>(context_.loop);
    Integer elapsed = 0;
    while (true) {
        if (loop) drainReady(*loop, 64);
        refresh();
        auto found = query(root_, selector, redact_, collectSecrets());
        filterWaitNodes(found, stateName);
        if (!found.empty())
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
    const auto secrets = collectSecrets();
    std::unordered_set<std::string> livePasswordIds;
    collectPasswordIdsRec(root_, {}, 0, livePasswordIds);
    if (committedSnapshot_) rememberPasswordIds(*committedSnapshot_, livePasswordIds);
    Array updates;
    for (const auto& item : a11yObserver_->drain()) {
        const bool password = livePasswordIds.contains(item.semanticId) ||
                              pendingPasswordIds_.contains(item.semanticId);
        updates.emplace_back(describeA11yUpdate(item, redact_, password, secrets));
        // A replacement can reuse the same path later in this batch.
        if (item.kind == A11yUpdateKind::Removed) pendingPasswordIds_.erase(item.semanticId);
    }
    pendingPasswordIds_ = std::move(livePasswordIds);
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
        {"session.hello", &AgentBridge::cmdSessionHello},
        {"tree.query", &AgentBridge::cmdTreeQuery},
        {"tree.snapshot", &AgentBridge::cmdTreeSnapshot},
        {"tree.diff", &AgentBridge::cmdTreeDiff},
        {"node.inspect", &AgentBridge::cmdNodeInspect},
        {"agent.act", &AgentBridge::cmdAgentAct},
        {"frame.settle", &AgentBridge::cmdFrameSettle},
        {"frame.screenshot", &AgentBridge::cmdFrameScreenshot},
        {"frame.capture", &AgentBridge::cmdFrameCapture},
        {"frame.checkpoint", &AgentBridge::cmdFrameCheckpoint},
        {"frame.diff", &AgentBridge::cmdFrameDiff},
        {"frame.drawDiff", &AgentBridge::cmdFrameDrawDiff},
        {"audit.sweep", &AgentBridge::cmdAuditSweep},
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

const Object& requestParams(const Object& obj) {
    static const Object empty;
    if (!obj.contains("params")) return empty;
    auto* params = field(obj, "params").getIf<Object>();
    if (!params) throw invalid;
    return *params;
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
        observePasswordSecrets(root_, observedPasswordSecrets_);
        auto result = execute(stringParam(*obj, "method"), requestParams(*obj));
        reply = Object{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
    } catch (DetailedFailure failure) {
        reply = detailedError(id, std::move(failure), revision_, redact_, collectSecrets());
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

namespace {
constexpr Failure captureFailed{-32007, "SCREENSHOT_FAILED"};

std::vector<std::uint8_t> encodeImage(const gfx::Image& image) {
    auto bytes = gfx::encodePng(image);
    if (bytes.empty()) throw captureFailed;
    return bytes;
}

void writeImage(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    if (!core::AtomicFile::write(path, {reinterpret_cast<const char*>(bytes.data()), bytes.size()}))
        throw captureFailed;
}

gfx::Vec2 cropCapture(gfx::Image& image, const Object& params, float scale) {
    if (!params.contains("crop")) return {};
    auto* crop = field(params, "crop").getIf<Object>();
    if (!crop) throw invalid;
    gfx::RectF rect{number(field(*crop, "x")), number(field(*crop, "y")),
                    number(field(*crop, "width")), number(field(*crop, "height"))};
    auto cropped = cropRgba(image, rect, scale);
    if (!cropped) throw invalid;
    image = std::move(*cropped);
    return {float(std::floor(double(std::max(rect.x, 0.f)) * scale) / scale),
            float(std::floor(double(std::max(rect.y, 0.f)) * scale) / scale)};
}

// The semantic tree deliberately excludes the inspector. Keep its inputs
// covered too when a caller explicitly includes that subtree in the capture.
void overlayMasks(const Widget& w, bool overlay, bool sensitiveParent, SemanticSnapshot& masks) {
    if (!w.visible) return;
    overlay |= w.isDevToolsOverlay;
    sensitiveParent |= w.sensitiveData;
    if (overlay && (sensitiveParent || isPasswordWidget(w))) {
        auto& node = masks.nodes.emplace_back();
        node.clippedBounds = w.clippedBounds;
        node.sensitive = sensitiveParent;
        if (isPasswordWidget(w)) node.text.emplace().password = true;
    }
    for (const auto& child : w.children()) overlayMasks(*child, overlay, sensitiveParent, masks);
}

struct MaskedFrame {
    gfx::Image image;
    std::size_t masked;
};

MaskedFrame maskedFrame(const gfx::SoftwareBackend& backend, const AgentBridge& bridge,
                        const Widget& root, bool includeOverlays, bool maskSensitive = true) {
    auto image = copyUnpremultipliedRgba(backend);
    float scale = bridge.viewportScale();
    auto count = maskSensitivePixels(image, *bridge.committedSnapshot(), scale, maskSensitive);
    if (includeOverlays) {
        SemanticSnapshot masks;
        overlayMasks(root, false, false, masks);
        count += maskSensitivePixels(image, masks, scale, maskSensitive);
    }
    return {std::move(image), count};
}

Array markLegend(gfx::Image& image, std::vector<RefEntry> refs, UiContext& ctx, float scale,
                 gfx::Vec2 origin, std::size_t limit) {
    for (auto& ref : refs) {
        ref.clippedBounds.x -= origin.x;
        ref.clippedBounds.y -= origin.y;
    }
    Array legend;
    for (const auto& mark : renderSomOverlay(image, refs, ctx, scale, limit)) {
        const auto& r = *std::ranges::find(refs, mark.ref, &RefEntry::ref);
        legend.emplace_back(Object{{"ref", mark.ref}, {"nodeId", std::to_string(mark.nodeId)},
                                   {"semanticId", r.sensitive ? "[redacted]" : mark.semanticId},
                                   {"name", r.name}, {"role", roleName(mark.role)},
                                   {"bounds", bounds(mark.bounds)}, {"badgeBounds", bounds(mark.badgeBounds)}});
    }
    return legend;
}

void annotateAudit(gfx::Image& image, const AgentBridge& bridge, UiContext& ctx,
                   const gfx::DrawList& frame, const gfx::SoftwareBackend& backend, gfx::Vec2 origin) {
    auto report = agent::auditPassive(frame, *bridge.committedSnapshot(),
                                      backend.pixels(), backend.width(), backend.height(), &ctx);
    for (auto& v : report.violations) {
        for (auto* r : {&v.bounds, &v.relatedBounds}) {
            r->x -= origin.x;
            r->y -= origin.y;
        }
    }
    renderAuditOverlay(image, report, ctx, bridge.viewportScale());
}

std::vector<DrawNodeSummary> privateSummaries(const AgentBridge& bridge, const UiContext& context,
                                               const gfx::DrawList& frame) {
    auto summaries = summarizeDrawList(frame, context);
    std::unordered_set<NodeId> sensitiveIds;
    for (const auto& node : bridge.committedSnapshot()->nodes)
        if (node.sensitive) sensitiveIds.insert(node.id);
    for (auto& s : summaries)
        if (sensitiveIds.contains(s.nodeId)) s.semanticId = "[redacted]";
    return summaries;
}
} // namespace

std::filesystem::path AgentBridge::visualPath(const Object& params, const char* key) const {
    if (!params.contains(key)) return {};
    std::filesystem::path relative(stringParam(params, key));
    if (!isRelativeSafePath(relative)) throw invalid;
    auto path = resolveArtifactPath(relative);
    if (!path) throw invalid;
    return *path;
}

struct AgentBridge::Capture {
    const AgentBridge& live;
    std::optional<gfx::DrawList> hidden{};
    gfx::SoftwareBackend local{};

    const gfx::DrawList& frame() const { return hidden ? *hidden : live.frame_; }
    const gfx::SoftwareBackend& pixels() const { return hidden ? local : live.pixels_; }
};

AgentBridge::Capture AgentBridge::renderCapture(const Object& params, bool includeOverlays,
                                               bool rasterize) {
    if (boolParam(params, "settle", true)) {
        if (!settle()) throw Failure{-32006, "NOT_SETTLED"};
    } else {
        refresh();
        presentFrame();
    }
    Capture capture{*this};
    if (includeOverlays) return capture;

    HiddenOverlays guard(context_);
    guard.hide(root_);
    if (guard.hidden.empty()) return capture;
    // Repaint at the committed geometry. RenderFrame would change the layout
    // hash, clear overlay focus and publish a transient semantic snapshot.
    gfx::Painter painter(capture.hidden.emplace());
    context_.fill(painter, root_.bounds, context_.theme.window);
    root_.paintTree(painter, context_);
    if (!rasterize) return capture;
    if (!capture.local.resize(pixels_.width(), pixels_.height(), gfx::FramebufferFormat::RGBA8))
        throw captureFailed;
    capture.local.render(capture.frame(), context_.glyphs.atlas, context_.sprites.atlas);
    return capture;
}

Object AgentBridge::cmdFrameCapture(const Object& params) {
    const auto path = visualPath(params, "path");
    const bool base64 = boolParam(params, "base64", path.empty());
    const bool include = boolParam(params, "includeOverlays");
    const bool mask = boolParam(params, "maskSensitive", true);
    const bool som = boolParam(params, "som");
    const bool audit = boolParam(params, "auditOverlay");
    const auto limit = intParam(params, "maxMarks", 1, 24, 24);
    auto capture = renderCapture(params, include);
    const auto& backend = capture.pixels();
    auto [image, count] = maskedFrame(backend, *this, root_, include, mask);
    auto origin = cropCapture(image, params, scale_);
    Object out{{"width", Integer(image.width)}, {"height", Integer(image.height)}, {"scale", scale_},
               {"source", "software"}, {"maskedRegions", Integer(count)},
               {"frameDigest", std::to_string(backend.frameDigest())}};
    if (audit) annotateAudit(image, *this, context_, capture.frame(), backend, origin);
    if (som) {
        publishRefs();
        out["marks"] = markLegend(image, currentRefs(), context_, scale_, origin, limit);
    }
    auto png = encodeImage(image);
    out["bytes"] = Integer(png.size());
    if (base64) out["pngBase64"] = encodeBase64(png);
    if (!path.empty()) {
        writeImage(path, png);
        out["path"] = stringParam(params, "path");
    }
    return out;
}

Object AgentBridge::cmdFrameCheckpoint(const Object& params) {
    auto name = stringParam(params, "name");
    if (params.contains("name") && name.empty()) throw invalid;
    const bool include = boolParam(params, "includeOverlays");
    auto capture = renderCapture(params, include);
    const auto& backend = capture.pixels();
    auto frame = maskedFrame(backend, *this, root_, include);
    auto summaries = privateSummaries(*this, context_, capture.frame());
    const auto secrets = collectSecrets();
    for (auto& s : summaries) redactString(s.semanticId, redact_, secrets);
    const auto* entry = checkpoints_->put({std::string(name), backend.width(), backend.height(), scale_,
                                          backend.frameDigest(), encodeImage(frame.image),
                                          capture.frame().prims().size(), std::move(summaries), include});
    if (!entry) throw Failure{-32007, "CHECKPOINT_TOO_LARGE"};
    return {{"checkpointId", entry->id}, {"width", Integer(entry->width)},
            {"height", Integer(entry->height)}, {"bytes", Integer(entry->pngBytes.size())},
            {"frameDigest", std::to_string(entry->frameDigest)},
            {"checkpointCount", Integer(checkpoints_->size())}};
}

namespace {
const CheckpointStore::Entry& checkpoint(CheckpointStore& store, View id) {
    if (id.empty()) throw invalid;
    auto* entry = store.get(id);
    if (!entry) throw Failure{-32001, "CHECKPOINT_NOT_FOUND"};
    return *entry;
}

gfx::Image decodeImage(std::span<const std::uint8_t> bytes) {
    // decodePng enforces the same pixel cap before allocating its output.
    auto image = gfx::decodePng(bytes);
    if (!image || std::uint64_t(image->width) * image->height > kMaxFramebufferPixels) throw invalid;
    return std::move(*image);
}

gfx::Image loadBaseline(const std::filesystem::path& path) {
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    if (ec || size > 96 * 1024 * 1024) throw invalid;
    std::ifstream input(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(size);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size))) throw invalid;
    return decodeImage(bytes);
}

Object diffResponse(const ImageDiffResult& diff, const Object& params,
                    const std::filesystem::path& path, bool inlineImage) {
    auto json = diff.toJson();
    auto& out = *json.getIf<Object>();
    if (diff.diffImage) {
        auto png = encodeImage(*diff.diffImage);
        if (inlineImage) out["diffPngBase64"] = encodeBase64(png);
        if (!path.empty()) {
            writeImage(path, png);
            out["diffPath"] = stringParam(params, "diffPath");
        }
    }
    return std::move(out);
}
} // namespace

Object AgentBridge::cmdFrameDiff(const Object& params) {
    if (params.contains("against") == params.contains("baselinePath")) throw invalid;
    auto path = visualPath(params, "diffPath");
    auto baseline = visualPath(params, "baselinePath");
    auto tolerance = unsigned(intParam(params, "tolerance", 0, 255, 0));
    bool inlineImage = boolParam(params, "includeDiffImage");
    const auto* entry = baseline.empty() ? &checkpoint(*checkpoints_, stringParam(params, "against"))
                                         : nullptr;
    auto before = entry ? decodeImage(entry->pngBytes) : loadBaseline(baseline);
    gfx::Image after;
    if (params.contains("from")) {
        after = decodeImage(checkpoint(*checkpoints_, stringParam(params, "from")).pngBytes);
    } else {
        const bool include = boolParam(params, "includeOverlays", entry && entry->includeOverlays);
        const bool mask = boolParam(params, "maskSensitive", true);
        auto capture = renderCapture(params, include);
        after = maskedFrame(capture.pixels(), *this, root_, include, mask).image;
        cropCapture(after, params, scale_);
    }
    auto diff = compareImages(before, after, inlineImage || !path.empty(), tolerance);
    return diffResponse(diff, params, path, inlineImage);
}

Object AgentBridge::cmdFrameDrawDiff(const Object& params) {
    const auto& entry = checkpoint(*checkpoints_, stringParam(params, "against"));
    auto capture = renderCapture(params, entry.includeOverlays, false);
    auto after = privateSummaries(*this, context_, capture.frame());
    auto secrets = collectSecrets();
    for (auto& s : after) redactString(s.semanticId, redact_, secrets);
    auto json = diffDrawLists(entry.drawSummaries, after, entry.primCount, capture.frame().prims().size()).toJson();
    redactJson(json, redact_, secrets);
    return std::move(*json.getIf<Object>());
}

namespace {
template<class T, class Parse>
void sweepAxis(const Object& params, const char* key, std::vector<T>& axis, Parse parse) {
    if (!params.contains(key)) return;
    auto* values = field(params, key).getIf<Array>();
    if (!values || values->empty()) throw invalid;
    axis.clear();
    for (const auto& value : *values) axis.push_back(parse(value));
}

Theme sweepTheme(const Json& value) {
    auto* name = value.getIf<std::string>();
    if (!name) throw invalid;
    if (*name == "Daylight" || *name == "Light") return Theme::Daylight;
    if (*name == "Midnight" || *name == "Dark") return Theme::Midnight;
    if (*name == "Paper") return Theme::Paper;
    // Graphite is the built-in near-black palette with near-white text.
    if (*name == "HighContrast") return Theme::Graphite;
    throw invalid;
}

LayoutDirection sweepDirection(const Json& value) {
    if (value == Json("ltr")) return LayoutDirection::Ltr;
    if (value == Json("rtl")) return LayoutDirection::Rtl;
    throw invalid;
}

SweepConfig sweepConfig(const Object& p) {
    SweepConfig cfg;
    sweepAxis(p, "widths", cfg.widths, [](const Json& value) {
        auto* width = value.getIf<Integer>();
        if (!width || *width < 1 || *width > 16384) throw invalid;
        return unsigned(*width);
    });
    sweepAxis(p, "scales", cfg.scales, [](const Json& value) {
        float scale = number(value);
        if (scale <= 0 || scale > 8) throw invalid;
        return scale;
    });
    sweepAxis(p, "themes", cfg.themes, sweepTheme);
    sweepAxis(p, "directions", cfg.directions, sweepDirection);
    cfg.height = unsigned(intParam(p, "height", 1, 16384, cfg.height));
    cfg.minShrinkWidth = unsigned(intParam(p, "minShrinkWidth", 1, 16384, cfg.minShrinkWidth));
    cfg.maxConfigs = intParam(p, "maxConfigs", 1, 32, 32);
    cfg.shrinkBreakingWidth = boolParam(p, "shrinkBreakingWidth", cfg.shrinkBreakingWidth);
    cfg.auditOptions = parseAuditOptions(p);
    return cfg;
}

struct SensitiveNodes {
    std::unordered_set<NodeId> nodes;
    std::unordered_set<std::string> ids;

    void collect(const Widget& widget, bool inherited = false) {
        const bool masked = inherited || widget.sensitiveData || isPasswordWidget(widget);
        if (masked) {
            nodes.insert(widget.nodeId());
            if (!widget.semanticId.empty()) ids.insert(widget.semanticId);
        }
        for (const auto& child : widget.children()) collect(*child, masked);
    }

    bool contains(const AuditViolation& issue) const {
        return nodes.contains(issue.nodeId) || nodes.contains(issue.relatedNodeId) ||
               ids.contains(issue.semanticId) || ids.contains(issue.relatedSemanticId);
    }
};
} // namespace

Object AgentBridge::cmdAuditSweep(const Object& params) {
    auto cfg = sweepConfig(params);
    auto sweep = runAuditSweep(root_, context_, cfg);
    SensitiveNodes sensitiveNodes;
    sensitiveNodes.collect(root_);
    const auto secrets = collectSecrets();
    auto scrub = [&](AuditViolation& issue) {
        redactViolation(issue, redact_, secrets, sensitiveNodes.contains(issue));
    };
    for (auto& failure : sweep.failures) {
        for (auto& issue : failure.report.violations) scrub(issue);
        if (failure.culprit) scrub(*failure.culprit);
    }
    auto report = sweep.toJson();
    // Re-establish the bridge viewport and frame ID map after the last probe.
    refresh();
    return std::move(*report.getIf<Object>());
}

} // namespace nuski::agent
