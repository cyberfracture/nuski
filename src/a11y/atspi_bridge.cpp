// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <nuski/a11y/atspi_bridge.h>
#include "native_snapshot.h"
#include <nuski/gfx/text_layout.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <unordered_map>
#include <utility>

namespace nuski::a11y {
namespace dbus {
std::vector<UnixAddress> parseUnixAddresses(std::string_view address);
}
namespace {
using namespace dbus;
using V = Value;
using Args = std::vector<V>;
using Id = ui::NodeId;
using Node = ui::A11yNode;
using Action = ui::SemanticAction;
using View = std::string_view;
constexpr auto bus = "org.freedesktop.DBus";
constexpr auto props = "org.freedesktop.DBus.Properties";
constexpr auto introspect = "org.freedesktop.DBus.Introspectable";
constexpr auto status = "org.a11y.Status";
constexpr auto launcher = "org.a11y.Bus";
constexpr auto launchPath = "/org/a11y/bus";
constexpr auto registry = "org.a11y.atspi.Registry";
constexpr auto root = "/org/a11y/atspi/accessible/root";
constexpr View prefix = "/org/a11y/atspi/accessible/";
constexpr auto cachePath = "/org/a11y/atspi/cache";
constexpr auto accessible = "org.a11y.atspi.Accessible";
constexpr auto component = "org.a11y.atspi.Component";
constexpr auto application = "org.a11y.atspi.Application";
constexpr auto action = "org.a11y.atspi.Action";
constexpr auto value = "org.a11y.atspi.Value";
constexpr auto text = "org.a11y.atspi.Text";
constexpr auto selection = "org.a11y.atspi.Selection";
constexpr auto tableIface = "org.a11y.atspi.Table";
constexpr auto tableCellIface = "org.a11y.atspi.TableCell";
constexpr auto cache = "org.a11y.atspi.Cache";
constexpr auto cacheItem = "((so)(so)(so)iiassusau)";
V u(unsigned n) {
    return V::number('u', n);
}
V i(int n) {
    return V::integer(n);
}
V str(View s) {
    // D-Bus strings cannot contain NUL. Keep offsets consistent with the Text interface.
    std::string result;
    std::size_t start = 0;
    for (std::size_t pos = 0; pos < s.size();) {
        auto [cp, next] = gfx::decodeUtf8(s, pos);
        if (cp == 0 || cp == 0xfffd) {
            result.append(s.substr(start, pos - start));
            result += "\ufffd";
            start = next;
        }
        pos = next;
    }
    result.append(s.substr(start));
    return V::text(std::move(result));
}
View exposedValue(const Node& n) {
    return n.sensitive ? View{} : visibleValue(n);
}
View exposedName(const Node& n) {
    if (n.sensitive) return {};
    if (n.tableCell && !n.value.empty()) return n.value;
    return n.name;
}
View exposedDescription(const Node& n) {
    return n.sensitive ? View{} : View{n.description};
}
V ref(const std::string& name, const std::string& path) {
    return V::structure({str(name), V::text(path, 'o')});
}
Id parsePath(View path, Id rootId) {
    if (path == root)
        return rootId;
    if (!path.starts_with(prefix))
        return 0;
    path.remove_prefix(prefix.size());
    Id id{};
    auto end = path.data() + path.size();
    auto r = std::from_chars(path.data(), end, id);
    if (r.ec != std::errc{} || r.ptr != end)
        return 0;
    return id;
}
struct Role {
    unsigned code;
    const char* name;
};
Role role(const Node& n) {
    static constexpr Role roles[] = {
        {69, "window"},        {39, "panel"},       {29, "label"},        {43, "push button"},
        {62, "toggle button"}, {7, "check box"},    {44, "radio button"}, {39, "panel"},
        {11, "combo box"},     {79, "entry"},       {61, "text"},         {31, "list"},
        {32, "list item"},     {49, "scroll pane"}, {33, "menu"},         {35, "menu item"},
        {16, "dialog"},        {32, "list item"},   {51, "slider"},       {42, "progress bar"},
        {38, "page tab list"}, {37, "page tab"},    {53, "split pane"},   {27, "image"},
        {2, "alert"},          {55, "table"},       {90, "table row"},    {56, "table cell"},
        {65, "tree"},          {91, "tree item"},   {34, "menu bar"},     {63, "tool bar"},
        {54, "status bar"},    {52, "spin button"}, {63, "tool bar"},     {61, "text"}};
    static_assert(std::size(roles) == static_cast<unsigned>(ui::SemanticRole::RichText) + 1);
    if (password(n))
        return {40, "password text"};
    if (!n.parentId)
        return {75, "application"};
    return roles[static_cast<unsigned>(n.role)];
}
struct Operation {
    Action code;
    const char* name;
};
std::vector<Operation> operations(const Node& n) {
    static constexpr Operation all[] = {{Action::Click, "click"},
                                        {Action::Focus, "focus"},
                                        {Action::Toggle, "toggle"},
                                        {Action::Select, "select"},
                                        {Action::Expand, "expand"},
                                        {Action::Collapse, "collapse"},
                                        {Action::Increment, "increment"},
                                        {Action::Decrement, "decrement"},
                                        {Action::ScrollIntoView, "scroll into view"}};
    std::vector<Operation> result;
    for (auto op : all)
        if (n.actions & ui::actionBit(op.code))
            result.push_back(op);
    return result;
}
struct State {
    unsigned bit;
    const char* name;
    bool ui::SemanticStates::* flag;
};
constexpr State states[] = {
    {4, "checked", &ui::SemanticStates::checked},    {8, "enabled", &ui::SemanticStates::enabled},
    {10, "expanded", &ui::SemanticStates::expanded}, {11, "focusable", &ui::SemanticStates::focusable},
    {12, "focused", &ui::SemanticStates::focused},   {20, "pressed", &ui::SemanticStates::pressed},
    {23, "selected", &ui::SemanticStates::selected}};
unsigned extraStateBits(const Node& n) noexcept {
    unsigned bits = 0;
    if (n.tableCell && n.tableCell->multiSelected) bits |= 1u << 23;
    if (n.states.enabled) bits |= 1u << 24;
    if (!n.clippedBounds.empty()) bits |= 1u << 25;
    if (n.actions & ui::actionBit(Action::Select)) bits |= 1u << 22;
    if (n.text && !n.text->readOnly) bits |= 1u << 7;
    return bits;
}
V stateSet(const Node& n) {
    unsigned low = (1u << 30) | extraStateBits(n);
    for (auto st : states)
        if (n.states.*st.flag)
            low |= 1u << st.bit;
    unsigned high = (n.actions & ui::actionBit(Action::Toggle)) ? 1u << 9 : 0;
    return V::array("u", {u(low), u(high)});
}
void addRoleInterfaces(const Node& n, std::vector<std::string>& names) {
    if (n.role == ui::SemanticRole::Table)
        names.emplace_back(tableIface);
    if (n.role == ui::SemanticRole::TableCell || n.tableCell.has_value())
        names.emplace_back(tableCellIface);
    if (n.text || n.role == ui::SemanticRole::RichText || n.tableCell)
        names.emplace_back(text);
    if (!n.children.empty())
        names.emplace_back(selection);
}
std::vector<std::string> interfaces(const Node& n) {
    std::vector<std::string> names{accessible, component};
    if (!n.parentId)
        names.emplace_back(application);
    if (!operations(n).empty())
        names.emplace_back(action);
    if (n.range && !password(n) && !n.sensitive)
        names.emplace_back(value);
    addRoleInterfaces(n, names);
    return names;
}
std::vector<char32_t> decodeCodepoints(View s) {
    std::vector<char32_t> cps;
    for (std::size_t pos = 0; pos < s.size();) {
        auto [cp, next] = gfx::decodeUtf8(s, pos);
        cps.push_back(cp);
        pos = next;
    }
    return cps;
}
bool isAsciiAlnumOrUnder(char32_t cp) noexcept {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') ||
           cp == '_';
}
bool isWordChar(char32_t cp) noexcept {
    if (isAsciiAlnumOrUnder(cp)) return true;
    return cp >= 0x80 && cp != 0x00A0 && cp != 0xFFFD;
}
bool isHorizontalSpace(char32_t cp) noexcept {
    return cp == ' ' || cp == '\t';
}
std::size_t skipSpaceForward(const std::vector<char32_t>& cps, std::size_t pos,
                             std::size_t limit) noexcept {
    while (pos < limit && isHorizontalSpace(cps[pos])) ++pos;
    return pos;
}
bool isSentenceEnd(char32_t cp) noexcept {
    return cp == '.' || cp == '!' || cp == '?' || cp == '\n';
}
std::size_t skipBackWhile(const std::vector<char32_t>& cps, std::size_t pos, bool word) noexcept {
    while (pos > 0 && isWordChar(cps[pos - 1]) == word) --pos;
    return pos;
}
std::size_t skipForwardWhile(const std::vector<char32_t>& cps, std::size_t pos, bool word) noexcept {
    while (pos < cps.size() && isWordChar(cps[pos]) == word) ++pos;
    return pos;
}
std::pair<std::size_t, std::size_t> wordStartSpan(const std::vector<char32_t>& cps,
                                                  std::size_t pos) noexcept {
    std::size_t start = pos;
    if (!isWordChar(cps[start])) start = skipBackWhile(cps, start, false);
    start = skipBackWhile(cps, start, true);
    std::size_t end = skipForwardWhile(cps, start, true);
    end = skipForwardWhile(cps, end, false);
    return {start, end};
}
std::pair<std::size_t, std::size_t> wordEndSpan(const std::vector<char32_t>& cps,
                                                std::size_t pos) noexcept {
    std::size_t start = pos;
    if (isWordChar(cps[start])) start = skipBackWhile(cps, start, true);
    start = skipBackWhile(cps, start, false);
    std::size_t end = skipForwardWhile(cps, pos, false);
    end = skipForwardWhile(cps, end, true);
    return {start, end};
}
std::pair<std::size_t, std::size_t> sentenceStartSpan(const std::vector<char32_t>& cps,
                                                      std::size_t pos) noexcept {
    std::size_t start = pos;
    while (start > 0 && !isSentenceEnd(cps[start - 1])) --start;
    start = skipSpaceForward(cps, start, pos);
    std::size_t end = pos;
    while (end < cps.size() && !isSentenceEnd(cps[end])) ++end;
    if (end < cps.size()) ++end;
    end = skipSpaceForward(cps, end, cps.size());
    return {start, end};
}
std::pair<std::size_t, std::size_t> sentenceEndSpan(const std::vector<char32_t>& cps,
                                                    std::size_t pos) noexcept {
    std::size_t start = pos;
    while (start > 0 && !isSentenceEnd(cps[start - 1])) --start;
    if (start > 0 && cps[start - 1] != '\n') --start;
    std::size_t end = pos;
    while (end < cps.size() && !isSentenceEnd(cps[end])) ++end;
    if (end < cps.size() && cps[end] != '\n') ++end;
    return {start, end};
}
std::pair<std::size_t, std::size_t> lineStartSpan(const std::vector<char32_t>& cps,
                                                  std::size_t pos) noexcept {
    std::size_t start = pos;
    while (start > 0 && cps[start - 1] != '\n') --start;
    std::size_t end = pos;
    while (end < cps.size() && cps[end] != '\n') ++end;
    if (end < cps.size()) ++end;
    return {start, end};
}
std::pair<std::size_t, std::size_t> lineEndSpan(const std::vector<char32_t>& cps,
                                                std::size_t pos) noexcept {
    std::size_t start = pos;
    while (start > 0 && cps[start - 1] != '\n') --start;
    if (start > 0) --start;
    std::size_t end = pos;
    while (end < cps.size() && cps[end] != '\n') ++end;
    return {start, end};
}
std::pair<std::size_t, std::size_t> textBoundarySpan(const std::vector<char32_t>& cps,
                                                     std::size_t pos, int boundary) noexcept {
    switch (boundary) {
    case 0: return {pos, std::min(pos + 1, cps.size())};
    case 1: return wordStartSpan(cps, pos);
    case 2: return wordEndSpan(cps, pos);
    case 3: return sentenceStartSpan(cps, pos);
    case 4: return sentenceEndSpan(cps, pos);
    case 5: return lineStartSpan(cps, pos);
    case 6: return lineEndSpan(cps, pos);
    default: return {pos, pos};
    }
}
Id tableOwnerId(const ui::SemanticSnapshot& snapshot, const Node& node) {
    Id cur = node.parentId;
    for (std::size_t depth = 0; cur && depth < snapshot.nodes.size(); ++depth) {
        const auto* p = snapshot.find(cur);
        if (!p) return 0;
        if (p->role == ui::SemanticRole::Table) return p->id;
        cur = p->parentId;
    }
    return 0;
}
struct TableDims {
    int rows{};
    int cols{};
    int selectedRows{};
};
TableDims tableDimensions(const ui::SemanticSnapshot& snapshot, const Node& table) {
    TableDims dims{static_cast<int>(table.children.size())};
    for (auto rowId : table.children) {
        const auto* row = snapshot.find(rowId);
        if (!row) continue;
        dims.rows = std::max(dims.rows, static_cast<int>(row->setSize));
        if (row->states.selected) ++dims.selectedRows;
        for (auto cellId : row->children) {
            const auto* cell = snapshot.find(cellId);
            if (cell && cell->tableCell) {
                const int endCol = static_cast<int>(cell->tableCell->colIndex + cell->tableCell->colSpan);
                dims.cols = std::max({dims.cols, endCol, static_cast<int>(cell->setSize)});
            }
        }
    }
    return dims;
}
V attribute(View key, View value) {
    // Accessible.GetAttributes returns a{ss}. Value::entry builds a variant for a{sv}.
    return {"{ss}", 0, {}, {str(key), str(value)}};
}
void addTableCellAttributes(const Node& n, Args& attrs) {
    if (!n.tableCell) return;
    const auto& c = *n.tableCell;
    attrs.push_back(attribute("row-index", std::to_string(c.rowIndex)));
    attrs.push_back(attribute("column-index", std::to_string(c.colIndex)));
    if (!n.sensitive) attrs.push_back(attribute("column-header", c.headerText));
    attrs.push_back(attribute("multi-selected", c.multiSelected ? "true" : "false"));
    if (!n.rowKey.empty() && !n.sensitive) {
        attrs.push_back(attribute("row-key", n.rowKey));
    }
}
V nodeAttributes(const Node& n) {
    Args attrs;
    addTableCellAttributes(n, attrs);
    if (n.text && n.text->multiline)
        attrs.push_back(attribute("multiline", "true"));
    if (n.text && n.text->readOnly)
        attrs.push_back(attribute("readonly", "true"));
    if (n.role == ui::SemanticRole::RichText)
        attrs.push_back(attribute("rich-text", "true"));
    return V::array("{ss}", std::move(attrs));
}
V interfaceList(const Node& n) {
    Args a;
    for (auto& s : interfaces(n))
        a.push_back(str(s));
    return V::array("s", std::move(a));
}
int caret(const Node& n) {
    return n.text ? static_cast<int>(codepointOffset(exposedValue(n), n.text->caretByte)) : 0;
}
int anchor(const Node& n) {
    return n.text ? static_cast<int>(codepointOffset(exposedValue(n), n.text->anchorByte)) : 0;
}
int pixels(double d) {
    if (!std::isfinite(d))
        return 0;
    return static_cast<int>(std::clamp(d, -2147483648., 2147483647.));
}
Id at(const std::vector<Id>& ids, int index) {
    return static_cast<std::size_t>(index) < ids.size() ? ids[index] : 0;
}
struct Tree {
    Snapshot snapshot;
    std::string name;
    V desktop = ref(registry, root);
    int appId{};
    std::string path(Id id) const {
        if (!id)
            return "/org/a11y/atspi/null";
        if (id == snapshot->rootId)
            return root;
        return std::string(prefix) + std::to_string(id);
    }
    V reference(Id id) const { return ref(id ? name : "", path(id)); }
    V parent(const Node& n) const { return n.parentId ? reference(n.parentId) : desktop; }
    int index(const Node& n) const {
        auto p = snapshot->find(n.parentId);
        if (!p)
            return -1;
        auto& c = p->children;
        auto it = std::find(c.begin(), c.end(), n.id);
        return it == c.end() ? -1 : static_cast<int>(it - c.begin());
    }
    V items() const {
        Args rows;
        rows.reserve(snapshot->nodes.size());
        std::unordered_map<Id, int> indices;
        for (auto& n : snapshot->nodes) {
            int j = 0;
            for (auto id : n.children)
                indices[id] = j++;
            rows.push_back(
                V::structure({reference(n.id), reference(snapshot->rootId), parent(n),
                              i(n.parentId ? indices[n.id] : -1), i(j), interfaceList(n), str(exposedName(n)),
                              u(role(n).code), str(exposedDescription(n)), stateSet(n)}));
        }
        return V::array(cacheItem, std::move(rows));
    }
};
struct InvalidArgs {};
struct Unknown {};
struct Query {
    Tree& tree;
    UiaBridge& model;
    const Node& node;
    const Message& request;
    const Args& args;
    int arg(int j = 0) const { return args[j].asInt(); }
    bool perform(Action op, Id id, double number = 0) const {
        ui::SemanticActionRequest r;
        r.targetId = id;
        r.action = op;
        r.numberArg = number;
        return model.perform(r);
    }
    V children() const {
        Args a;
        a.reserve(node.children.size());
        for (auto id : node.children)
            a.push_back(tree.reference(id));
        return V::array("(so)", std::move(a));
    }
    std::vector<Id> selected() const {
        std::vector<Id> ids;
        for (auto id : node.children) {
            auto child = tree.snapshot->find(id);
            if (child && child->states.selected)
                ids.push_back(id);
        }
        return ids;
    }
    Args accessibleStructure() const {
        auto& m = request.member;
        if (m == "GetChildren")
            return {children()};
        if (m == "GetChildAtIndex")
            return {tree.reference(at(node.children, arg()))};
        if (m == "GetIndexInParent")
            return {i(tree.index(node))};
        return {};
    }
    Args accessibleDetails() const {
        auto& m = request.member;
        if (m == "GetRole")
            return {u(role(node).code)};
        if (m == "GetState")
            return {stateSet(node)};
        if (m == "GetInterfaces")
            return {interfaceList(node)};
        if (m == "GetApplication")
            return {tree.reference(tree.snapshot->rootId)};
        if (m == "GetAttributes")
            return {nodeAttributes(node)};
        if (m == "GetRelationSet")
            return {V::array("(ua(so))")};
        return {str(role(node).name)};
    }
    Args getAccessible() const {
        if (auto structure = accessibleStructure(); !structure.empty())
            return structure;
        return accessibleDetails();
    }
    Args actions() const {
        auto ops = operations(node);
        auto& m = request.member;
        if (m == "GetActions") {
            Args a;
            for (auto op : ops)
                a.push_back(V::structure({str(op.name), str(op.name), str("")}));
            return {V::array("(sss)", std::move(a))};
        }
        if (static_cast<std::size_t>(arg()) >= ops.size())
            throw InvalidArgs{};
        auto op = ops[arg()];
        if (m == "DoAction")
            return {V::boolean(perform(op.code, node.id))};
        return {str(m == "GetKeyBinding" ? "" : op.name)};
    }
    Args select() const {
        auto id = at(node.children, arg());
        if (request.member == "GetSelectedChild")
            return {tree.reference(at(selected(), arg()))};
        if (request.member == "SelectChild")
            return {V::boolean(perform(Action::Select, id))};
        auto child = tree.snapshot->find(id);
        return {V::boolean(child && child->states.selected)};
    }
    gfx::RectF bounds(unsigned coord) const {
        auto b = node.bounds;
        auto p = tree.snapshot->find(node.parentId);
        if (coord == 2 && p) {
            b.x -= p->bounds.x;
            b.y -= p->bounds.y;
        }
        return b;
    }
    Args hitTest() const {
        auto b = bounds(arg(2));
        double x = arg(), y = arg(1);
        bool inside = x >= b.x && x < b.right() && y >= b.y && y < b.bottom();
        if (request.member == "Contains")
            return {V::boolean(inside)};
        Id hit = 0;
        for (auto id : node.children) {
            auto child = tree.snapshot->find(id);
            if (child &&
                ui::contains(child->clippedBounds, x - b.x + node.bounds.x, y - b.y + node.bounds.y))
                hit = id;
        }
        return {tree.reference(hit)};
    }
    Args geometry() const {
        auto& m = request.member;
        if (m == "GrabFocus")
            return {V::boolean(perform(Action::Focus, node.id))};
        if (m == "GetAlpha")
            return {V::real(1)};
        if (m == "GetLayer")
            return {u(3)};
        if (m == "GetMDIZOrder")
            return {V::number('n', 0)};
        if (args.size() == 3)
            return hitTest();
        auto b = bounds(args.empty() ? 0 : arg());
        auto x = i(pixels(b.x)), y = i(pixels(b.y)), w = i(pixels(b.width)), h = i(pixels(b.height));
        if (m == "GetSize")
            return {w, h};
        if (m == "GetPosition")
            return {x, y};
        return {V::structure({x, y, w, h})};
    }
    Args setSelection() const {
        auto s = exposedValue(node);
        int start = arg(), end = start;
        if (args.size() == 3) {
            if (arg() != 0)
                throw InvalidArgs{};
            start = arg(1);
            end = arg(2);
        }
        auto count = static_cast<int>(codepointOffset(s, s.size()));
        if (start < 0 || end < 0 || std::max(start, end) > count || password(node) || node.sensitive)
            return {V::boolean(false)};
        ui::SemanticActionRequest r;
        r.targetId = node.id;
        r.action = Action::SetTextSelection;
        r.selAnchor = byteOffset(s, start);
        r.selCaret = byteOffset(s, end);
        return {V::boolean(model.perform(r))};
    }
    Args textAtOffset() const {
        const int boundary = arg(1);
        if (boundary < 0 || boundary > 6) throw InvalidArgs{};
        const auto s = exposedValue(node);
        const auto cps = decodeCodepoints(s);
        const int count = static_cast<int>(cps.size());
        const int rawOffset = arg();
        if (count == 0 || rawOffset >= count) {
            const int end = std::max(0, count);
            return {str(""), i(end), i(end)};
        }
        const std::size_t pos = static_cast<std::size_t>(std::max(rawOffset, 0));
        const auto [start, end] = textBoundarySpan(cps, pos, boundary);
        const auto startByte = byteOffset(s, start);
        const auto endByte = byteOffset(s, end);
        return {str(s.substr(startByte, std::max(startByte, endByte) - startByte)),
                i(static_cast<int>(start)), i(static_cast<int>(end))};
    }
    Args readText() const {
        auto s = exposedValue(node);
        auto& m = request.member;
        if (m == "GetTextAtOffset")
            return textAtOffset();
        if (m == "GetNSelections")
            return {i(caret(node) != anchor(node))};
        if (m == "GetSelection") {
            if (arg() != 0)
                throw InvalidArgs{};
            int a = anchor(node), b = caret(node);
            return {i(std::min(a, b)), i(std::max(a, b))};
        }
        auto begin = byteOffset(s, std::max(arg(), 0));
        auto end = arg(1) < 0 ? s.size() : byteOffset(s, arg(1));
        return {str(s.substr(begin, std::max(begin, end) - begin))};
    }
    Args tableCellCall() const {
        if (request.member == "GetRowColumnSpan") {
            if (!node.tableCell) return {V::boolean(false), i(-1), i(-1), i(0), i(0)};
            const auto& c = *node.tableCell;
            return {V::boolean(true), i(static_cast<int>(c.rowIndex)), i(static_cast<int>(c.colIndex)),
                    i(static_cast<int>(c.rowSpan)), i(static_cast<int>(c.colSpan))};
        }
        return {V::array("(so)")};
    }
    Args range() const {
        if (request.member == "SetCurrentValue")
            return {V::boolean(perform(Action::SetValue, node.id, args[0].asDouble()))};
        return {V::real(node.range->value)};
    }
    Args locale() const { return {str("C")}; }
    Args cacheItems() const { return {tree.items()}; }
    Args properties() const;
    Args describe() const;
};
using Handler = Args (Query::*)() const;
struct Method {
    View iface, name, in, out;
    Handler handle;
};
constexpr Method methods[] = {{accessible, "GetChildren", "", "a(so)", &Query::getAccessible},
                              {accessible, "GetChildAtIndex", "i", "(so)", &Query::getAccessible},
                              {accessible, "GetIndexInParent", "", "i", &Query::getAccessible},
                              {accessible, "GetRole", "", "u", &Query::getAccessible},
                              {accessible, "GetRoleName", "", "s", &Query::getAccessible},
                              {accessible, "GetLocalizedRoleName", "", "s", &Query::getAccessible},
                              {accessible, "GetState", "", "au", &Query::getAccessible},
                              {accessible, "GetInterfaces", "", "as", &Query::getAccessible},
                              {accessible, "GetApplication", "", "(so)", &Query::getAccessible},
                              {accessible, "GetAttributes", "", "a{ss}", &Query::getAccessible},
                              {accessible, "GetRelationSet", "", "a(ua(so))", &Query::getAccessible},
                              {application, "GetLocale", "u", "s", &Query::locale},
                              {action, "GetActions", "", "a(sss)", &Query::actions},
                              {action, "GetName", "i", "s", &Query::actions},
                              {action, "GetLocalizedName", "i", "s", &Query::actions},
                              {action, "GetDescription", "i", "s", &Query::actions},
                              {action, "GetKeyBinding", "i", "s", &Query::actions},
                              {action, "DoAction", "i", "b", &Query::actions},
                              {selection, "GetSelectedChild", "i", "(so)", &Query::select},
                              {selection, "SelectChild", "i", "b", &Query::select},
                              {selection, "IsChildSelected", "i", "b", &Query::select},
                              {component, "GetExtents", "u", "(iiii)", &Query::geometry},
                              {component, "GetSize", "", "ii", &Query::geometry},
                              {component, "GetPosition", "u", "ii", &Query::geometry},
                              {component, "Contains", "iiu", "b", &Query::geometry},
                              {component, "GetAccessibleAtPoint", "iiu", "(so)", &Query::geometry},
                              {component, "GetAlpha", "", "d", &Query::geometry},
                              {component, "GetLayer", "", "u", &Query::geometry},
                              {component, "GetMDIZOrder", "", "n", &Query::geometry},
                              {component, "GrabFocus", "", "b", &Query::geometry},
                              {text, "GetText", "ii", "s", &Query::readText},
                              {text, "GetTextAtOffset", "iu", "sii", &Query::readText},
                              {text, "GetNSelections", "", "i", &Query::readText},
                              {text, "GetSelection", "i", "ii", &Query::readText},
                              {text, "SetCaretOffset", "i", "b", &Query::setSelection},
                              {text, "SetSelection", "iii", "b", &Query::setSelection},
                              {tableCellIface, "GetRowColumnSpan", "", "biiii", &Query::tableCellCall},
                              {tableCellIface, "GetRowHeaderCells", "", "a(so)", &Query::tableCellCall},
                              {tableCellIface, "GetColumnHeaderCells", "", "a(so)", &Query::tableCellCall},
                              {value, "SetCurrentValue", "d", "b", &Query::range},
                              {value, "GetCurrentValue", "", "d", &Query::range},
                              {cache, "GetItems", "", "a((so)(so)(so)iiassusau)", &Query::cacheItems},
                              {props, "Get", "ss", "v", &Query::properties},
                              {props, "GetAll", "s", "a{sv}", &Query::properties},
                              {props, "Set", "ssv", "", &Query::properties},
                              {introspect, "Introspect", "", "s", &Query::describe}};
using Properties = std::vector<std::pair<std::string, V>>;
Properties tableCellProperties(const Query& q) {
    const auto& n = q.node;
    const auto row = n.tableCell ? static_cast<int>(n.tableCell->rowIndex) : -1;
    const auto col = n.tableCell ? static_cast<int>(n.tableCell->colIndex) : -1;
    const auto rowSpan = n.tableCell ? static_cast<int>(n.tableCell->rowSpan) : 1;
    const auto colSpan = n.tableCell ? static_cast<int>(n.tableCell->colSpan) : 1;
    return {{"RowSpan", i(rowSpan)},
            {"ColumnSpan", i(colSpan)},
            {"Position", V::structure({i(row), i(col)})},
            {"Table", q.tree.reference(tableOwnerId(*q.tree.snapshot, n))}};
}
Properties tableProperties(const Query& q) {
    const auto dims = tableDimensions(*q.tree.snapshot, q.node);
    return {{"NRows", i(dims.rows)},
            {"NColumns", i(dims.cols)},
            {"NSelectedRows", i(dims.selectedRows)},
            {"NSelectedColumns", i(0)}};
}
Properties propertyList(const Query& q, View iface) {
    auto& n = q.node;
    if (iface == accessible)
        return {{"Name", str(exposedName(n))},        {"Description", str(exposedDescription(n))},
                {"Parent", q.tree.parent(n)}, {"ChildCount", i(n.children.size())},
                {"Locale", str("C")},         {"AccessibleId", str(n.semanticId)}};
    if (iface == application)
        return {{"ToolkitName", str("Nuski")},
                {"Version", str("1")},
                {"ToolkitVersion", str("1")},
                {"AtspiVersion", str("2.1")},
                {"Id", i(q.tree.appId)}};
    if (iface == value)
        return {{"CurrentValue", V::real(n.range->value)},
                {"MinimumValue", V::real(n.range->min)},
                {"MaximumValue", V::real(n.range->max)},
                {"MinimumIncrement", V::real(n.range->step)},
                {"Text", str(exposedValue(n))}};
    if (iface == text)
        return {{"CaretOffset", i(caret(n))},
                {"CharacterCount", i(codepointOffset(exposedValue(n), exposedValue(n).size()))}};
    if (iface == action)
        return {{"NActions", i(operations(n).size())}};
    if (iface == selection)
        return {{"NSelectedChildren", i(q.selected().size())}};
    if (iface == tableIface)
        return tableProperties(q);
    if (iface == tableCellIface)
        return tableCellProperties(q);
    return {};
}
std::vector<std::string> exposed(const Query& q) {
    auto names = q.request.path == cachePath ? std::vector<std::string>{cache} : interfaces(q.node);
    names.emplace_back(props);
    names.emplace_back(introspect);
    return names;
}
void check(const Query& q, View iface) {
    auto list = exposed(q);
    if (std::find(list.begin(), list.end(), iface) == list.end())
        throw Unknown{};
}
Args writeProperty(const Query& q, View iface, View name, const V& v) {
    if (iface == application && name == "Id" && v.signature == "i") {
        q.tree.appId = v.asInt();
        return {};
    }
    if (iface == value && name == "CurrentValue" && v.signature == "d") {
        if (q.perform(Action::SetValue, q.node.id, v.asDouble()))
            return {};
    }
    throw InvalidArgs{};
}
Args Query::properties() const {
    auto& iface = args[0].string;
    check(*this, iface);
    if (args.size() == 3)
        return writeProperty(*this, iface, args[1].string, args[2].items[0]);
    Args entries;
    for (auto& [name, v] : propertyList(*this, iface)) {
        if (args.size() == 1)
            entries.push_back(V::entry(name, std::move(v)));
        else if (name == args[1].string)
            return {V::variant(std::move(v))};
    }
    if (args.size() != 1)
        throw Unknown{};
    return {V::array("{sv}", std::move(entries))};
}
std::string xmlArgs(View sig, std::string direction) {
    std::string xml;
    while (!sig.empty()) {
        auto n = sig.starts_with("a") || sig.starts_with("(") ? sig.size() : 1;
        xml += "<arg direction=\"" + direction + "\" type=\"" + std::string(sig.substr(0, n)) + "\"/>";
        sig.remove_prefix(n);
    }
    return xml;
}
Args Query::describe() const {
    std::string xml = "<node>";
    for (auto& iface : exposed(*this)) {
        xml += "<interface name=\"" + iface + "\">";
        for (auto& m : methods)
            if (iface == m.iface) {
                xml += "<method name=\"" + std::string(m.name) + "\">" + xmlArgs(m.in, "in") +
                       xmlArgs(m.out, "out") + "</method>";
            }
        for (auto& [name, v] : propertyList(*this, iface)) {
            auto access = name == "CurrentValue" || name == "Id" ? "readwrite" : "read";
            xml += "<property name=\"" + name + "\" type=\"" + v.signature + "\" access=\"" + access +
                   "\"/>";
        }
        xml += "</interface>";
    }
    return {str(xml + "</node>")};
}
Message error(const Message& m, std::string name) {
    auto reply = m.reply({str(name)});
    reply.type = Type::Error;
    reply.error = "org.freedesktop.DBus.Error." + name;
    return reply;
}
const Node* resolveNode(Tree& tree, const Message& m) {
    if (!tree.snapshot)
        return nullptr;
    auto rootId = tree.snapshot->rootId;
    auto id = m.path == cachePath ? rootId : parsePath(m.path, rootId);
    return tree.snapshot->find(id);
}
const Method* findMethod(const Message& m) {
    for (auto& method : methods) {
        if (method.iface == m.interface && method.name == m.member)
            return &method;
    }
    return nullptr;
}
Message invokeMethod(Query& q, const Method& method, const Message& m) {
    // Older callers send the boundary enum as a signed int.
    const bool signedBoundary = method.name == "GetTextAtOffset" && m.signature() == "ii";
    if (method.in != m.signature() && !signedBoundary)
        throw InvalidArgs{};
    return m.reply((q.*method.handle)());
}
Message serve(Tree& tree, UiaBridge& model, const Message& m) {
    auto* n = resolveNode(tree, m);
    if (!n)
        return error(m, "UnknownObject");
    Query q{tree, model, *n, m, m.body};
    try {
        check(q, m.interface);
        if (auto* method = findMethod(m))
            return invokeMethod(q, *method, m);
    } catch (InvalidArgs&) {
        return error(m, "InvalidArgs");
    } catch (Unknown&) {
    }
    return error(m, "UnknownMethod");
}

int connectOne(const UnixAddress& parsed, bool& inProgress) {
    inProgress = false;
    sockaddr_un addr{};
    if (parsed.name.size() >= sizeof addr.sun_path)
        return -1;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path + parsed.abstract, parsed.name.data(), parsed.name.size());
    auto len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + parsed.name.size() + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return -1;
    int rc;
    do {
        rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), len);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0)
        return fd;
    if (errno == EINPROGRESS) {
        inProgress = true;
        return fd;
    }
    close(fd);
    return -1;
}
int connectBus(View address, bool& inProgress) {
    inProgress = false;
    for (const auto& candidate : parseUnixAddresses(address)) {
        int fd = connectOne(candidate, inProgress);
        if (fd >= 0)
            return fd;
    }
    return -1;
}
std::string sessionBusAddress() {
    if (const char* addr = std::getenv("DBUS_SESSION_BUS_ADDRESS"); addr && addr[0] != '\0')
        return addr;
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && xdg[0] != '\0')
        return std::string("unix:path=") + xdg + "/bus";
    return {};
}
bool isWouldBlock(int err) noexcept {
    return err == EAGAIN || err == EWOULDBLOCK;
}
Message busCall(std::string method, Args args = {}) {
    return Message::call(bus, "/org/freedesktop/DBus", bus, std::move(method), std::move(args));
}
struct Peer {
    EventLoop& loop;
    int fd{-1};
    EventLoop::FdWatchId readWatch{}, writeWatch{};
    StreamParser parser;
    std::string auth;
    Bytes pending;
    std::size_t sent{};
    std::uint32_t serial{}, waiting{};
    bool connecting{};
    bool authenticated{};
    std::function<void()> disconnected;
    std::function<void(const Message&)> received;
    explicit Peer(EventLoop& l) : loop(l) {}
    ~Peer() { reset(); }
    void reset() {
        if (readWatch)
            loop.removeFdWatch(std::exchange(readWatch, 0));
        if (writeWatch)
            loop.removeFdWatch(std::exchange(writeWatch, 0));
        if (fd >= 0)
            close(std::exchange(fd, -1));
        parser.reset();
        pending.clear();
        sent = 0;
        serial = waiting = 0;
        auth.clear();
        connecting = false;
        authenticated = false;
    }
    void startAuth() {
        readWatch = loop.addFdWatch(fd, true, [this] { readReady(); });
        queue(externalAuth(geteuid()));
    }
    void completeConnect() {
        if (writeWatch)
            loop.removeFdWatch(std::exchange(writeWatch, 0));
        int err = 0;
        socklen_t len = sizeof(err);
        if (fd < 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0) {
            disconnected();
            return;
        }
        connecting = false;
        startAuth();
    }
    void attach(int socket, bool pendingConnect = false) {
        fd = socket;
        connecting = pendingConnect;
        if (connecting) {
            writeWatch = loop.addFdWatch(fd, false, [this] { completeConnect(); });
            return;
        }
        startAuth();
    }
    void armWriteWatch() {
        if (!writeWatch)
            writeWatch = loop.addFdWatch(fd, false, [this] { flush(); });
    }
    enum class FlushState { Complete, Blocked, Failed };
    FlushState flushPending() {
        while (sent < pending.size()) {
            auto n = send(fd, pending.data() + sent, pending.size() - sent, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (n > 0) {
                sent += n;
                continue;
            }
            if (n == 0)
                return FlushState::Failed;
            if (errno == EINTR)
                continue;
            return isWouldBlock(errno) ? FlushState::Blocked : FlushState::Failed;
        }
        return FlushState::Complete;
    }
    void flush() {
        if (fd < 0 || connecting)
            return;
        const auto state = flushPending();
        if (state == FlushState::Blocked) {
            armWriteWatch();
            return;
        }
        if (state == FlushState::Failed) {
            disconnected();
            return;
        }
        if (writeWatch)
            loop.removeFdWatch(std::exchange(writeWatch, 0));
        pending.clear();
        sent = 0;
    }
    void queue(std::span<const std::uint8_t> bytes) {
        if (fd < 0 || bytes.empty())
            return;
        if (pending.size() + bytes.size() > 2 * maxMessageSize) {
            disconnected();
            return;
        }
        pending.insert(pending.end(), bytes.begin(), bytes.end());
        flush();
    }
    void queue(View s) { queue({reinterpret_cast<const std::uint8_t*>(s.data()), s.size()}); }
    bool transmit(Message m, bool expect = false) {
        if (++serial == 0)
            ++serial;
        m.serial = serial;
        auto frame = encode(m);
        if (frame.empty())
            return false;
        if (expect)
            waiting = serial;
        queue(frame);
        return fd >= 0;
    }
    bool authorize(std::span<const std::uint8_t>& data) {
        while (!data.empty()) {
            auth += static_cast<char>(data.front());
            data = data.subspan(1);
            if (auth.size() > 256)
                return false;
            if (!auth.ends_with("\r\n"))
                continue;
            if (!authAccepted(auth))
                return false;
            authenticated = true;
            queue(beginSession);
            if (fd < 0)
                return false;
            return transmit(busCall("Hello"), true);
        }
        return fd >= 0;
    }
    bool consume(std::span<const std::uint8_t> data) {
        if (!authenticated && !authorize(data))
            return false;
        std::vector<Message> messages;
        if (!parser.feed(data, messages))
            return false;
        for (auto& m : messages) {
            if (fd < 0)
                break;
            received(m);
        }
        return true;
    }
    void failIfOpen() {
        if (fd >= 0)
            disconnected();
    }
    void readReady() {
        std::uint8_t buf[16384];
        for (int j = 0; j < 32 && fd >= 0; ++j) {
            auto n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && isWouldBlock(errno))
                return;
            if (n <= 0 || !consume({buf, static_cast<std::size_t>(n)})) {
                failIfOpen();
                return;
            }
        }
    }
};
bool response(Peer& p, const Message& m) {
    if (!p.waiting || m.replySerial != p.waiting)
        return false;
    if (m.type != Type::Return && m.type != Type::Error)
        return false;
    p.waiting = 0;
    return true;
}
bool correct(const Message& m, View sig) {
    return m.type == Type::Return && m.signature() == sig;
}
std::optional<bool> statusUpdate(const Message& m) {
    if (m.interface != props || m.member != "PropertiesChanged" || m.path != launchPath)
        return {};
    if (m.signature() != "sa{sv}as" || m.body[0].string != status)
        return {};
    for (auto& entry : m.body[1].items) {
        auto& v = entry.items[1].items.front();
        if (entry.items[0].string == "IsEnabled" && v.signature == "b")
            return v.bits != 0;
    }
    return {};
}
enum class Stage { Hello, Status, Dormant, Address, Connecting, Embed, Ready };
struct Events {
    Peer& peer;
    const Tree& tree;
    const ui::SemanticSnapshot& previous;
    void emit(Id id, std::string name, View detail, int first, V data) {
        auto msg =
            Message::call("", tree.path(id), "org.a11y.atspi.Event.Object", std::move(name),
                          {str(detail), i(first), i(0), V::variant(std::move(data)), V::array("{sv}")});
        msg.type = Type::Signal;
        peer.transmit(std::move(msg));
    }
    void stateChanges(const Node& old, const Node& n) {
        for (auto st : states)
            if (old.states.*st.flag != n.states.*st.flag)
                emit(n.id, "StateChanged", st.name, n.states.*st.flag, i(0));
    }
    void propertyChanges(const Node& old, const Node& n) {
        if (exposedName(old) != exposedName(n))
            emit(n.id, "PropertyChange", "accessible-name", 0, str(exposedName(n)));
        if (exposedDescription(old) != exposedDescription(n))
            emit(n.id, "PropertyChange", "accessible-description", 0, str(exposedDescription(n)));
        if (exposedValue(old) != exposedValue(n) || old.range != n.range)
            emit(n.id, "PropertyChange", "accessible-value", 0,
                 n.range && !password(n) && !n.sensitive ? V::real(n.range->value) : str(exposedValue(n)));
    }
    void changes(const Node& old, const Node& n) {
        stateChanges(old, n);
        propertyChanges(old, n);
        if (caret(old) != caret(n))
            emit(n.id, "TextCaretMoved", "", caret(n), i(0));
    }
    void child(const Node& n, bool added) {
        if (!n.parentId)
            return;
        const auto& s = added ? *tree.snapshot : previous;
        auto p = s.find(n.parentId);
        if (!p)
            return;
        auto idx = std::find(p->children.begin(), p->children.end(), n.id) - p->children.begin();
        emit(p->id, "ChildrenChanged", added ? "add" : "remove", idx, tree.reference(n.id));
    }
    void update(const Node& n) {
        auto old = previous.find(n.id);
        if (old)
            changes(*old, n);
        if (old && old->parentId != n.parentId)
            child(*old, false);
        if (!old || old->parentId != n.parentId)
            child(n, true);
    }
    void publish(const ui::SemanticDelta& delta) {
        for (auto id : delta.removed)
            if (auto n = previous.find(id))
                child(*n, false);
        for (auto& n : delta.upserts)
            if (auto current = tree.snapshot->find(n.id))
                update(*current);
        for (auto& a : delta.announcements)
            if (detail::canAnnounce(*tree.snapshot, a))
                emit(a.sourceId ? a.sourceId : tree.snapshot->rootId, "Announcement", "", a.polite ? 1 : 2,
                     str(a.title + " " + a.detail));
    }
};
} // namespace

struct AtspiBridge::Impl {
    EventLoop& loop;
    UiaBridge model;
    Peer session, access;
    Tree tree;
    Stage stage{Stage::Hello};
    int injected{-1};
    bool live{};
    unsigned retryAttempts_{0};
    EventLoop::TimerId retry{};
    Impl(EventLoop& l, ui::SemanticActionDispatcher dispatch)
        : loop(l), model(l, std::move(dispatch)), session(l), access(l) {
        session.disconnected = access.disconnected = [this] { disconnect(); };
        session.received = [this](const Message& m) { sessionMessage(m); };
        access.received = [this](const Message& m) { accessMessage(m); };
    }
    ~Impl() { stop(); }
    void disconnect() {
        constexpr unsigned kMaxRetryAttempts = 5;
        stage = Stage::Hello;
        session.reset();
        access.reset();
        model.onSnapshot({}, nullptr);
        tree.name.clear();
        tree.appId = 0;
        tree.desktop = ref(registry, root);
        if (injected >= 0)
            close(std::exchange(injected, -1));
        if (live && !retry && retryAttempts_ < kMaxRetryAttempts) {
            const int delayMs = 1000 << retryAttempts_;
            ++retryAttempts_;
            retry = loop.addTimer(delayMs, false, [this] {
                retry = 0;
                openSession();
            });
        }
    }
    void stop() {
        live = false;
        retryAttempts_ = 0;
        if (retry)
            loop.cancelTimer(std::exchange(retry, 0));
        disconnect();
    }
    void publishSnapshot(const Snapshot& source) {
        model.onSnapshot(source, nullptr);
        tree.snapshot = model.snapshot();
    }
    bool openAccessDirect(View addr) {
        bool inProgress = false;
        int fd = connectBus(addr, inProgress);
        if (fd < 0)
            return false;
        stage = Stage::Connecting;
        publishSnapshot(tree.snapshot);
        access.attach(fd, inProgress);
        return access.fd >= 0;
    }
    bool openSession() {
        if (const char* atspi = std::getenv("AT_SPI_BUS_ADDRESS"); atspi && atspi[0] != '\0') {
            if (openAccessDirect(atspi))
                return true;
        }
        auto addr = sessionBusAddress();
        if (addr.empty())
            return false;
        bool inProgress = false;
        int fd = connectBus(addr, inProgress);
        if (fd < 0) {
            disconnect();
            return false;
        }
        session.attach(fd, inProgress);
        return session.fd >= 0;
    }
    void monitor() {
        stage = Stage::Status;
        session.transmit(busCall(
            "AddMatch", {str("type='signal',sender='org.a11y.Bus',interface='org.freedesktop.DBus."
                             "Properties',member='PropertiesChanged',path='/org/a11y/bus'")}));
        session.transmit(
            Message::call(launcher, launchPath, props, "Get", {str(status), str("IsEnabled")}), true);
    }
    void enable(bool on) {
        if (!on) {
            retryAttempts_ = 0;
            access.reset();
            stage = Stage::Dormant;
            session.waiting = 0;
            model.onSnapshot({}, nullptr);
            tree.name.clear();
            tree.appId = 0;
            return;
        }
        if (stage != Stage::Dormant && stage != Stage::Status)
            return;
        stage = Stage::Address;
        session.transmit(Message::call(launcher, launchPath, launcher, "GetAddress"), true);
    }
    void address(const Message& m) {
        if (!correct(m, "s"))
            return disconnect();
        bool inProgress = false;
        int fd = injected >= 0 ? std::exchange(injected, -1) : connectBus(m.body.front().string, inProgress);
        if (fd < 0)
            return disconnect();
        stage = Stage::Connecting;
        publishSnapshot(tree.snapshot);
        access.attach(fd, inProgress);
    }
    void sessionSignal(const Message& m) {
        if (auto state = statusUpdate(m))
            enable(*state);
    }
    void helloReply(const Message& m) {
        if (!correct(m, "s"))
            return disconnect();
        monitor();
    }
    void statusReply(const Message& m) {
        if (stage != Stage::Status || !correct(m, "v"))
            return enable(false);
        auto& v = m.body.front().items.front();
        enable(v.signature == "b" && v.bits);
    }
    void sessionMessage(const Message& m) {
        if (m.type == Type::Signal) {
            sessionSignal(m);
            return;
        }
        if (!response(session, m))
            return;
        if (stage == Stage::Hello)
            return helloReply(m);
        if (stage == Stage::Address)
            return address(m);
        statusReply(m);
    }
    void accessMessage(const Message& m) {
        if (m.type == Type::Call) {
            auto result = serve(tree, model, m);
            if (!(m.flags & 1) && !access.transmit(std::move(result)))
                access.transmit(error(m, "Failed"));
            return;
        }
        if (!response(access, m))
            return;
        if (stage == Stage::Connecting && correct(m, "s")) {
            tree.name = m.body[0].string;
            stage = Stage::Embed;
            access.transmit(
                Message::call(registry, root, "org.a11y.atspi.Socket", "Embed", {ref(tree.name, root)}),
                true);
        } else if (stage == Stage::Embed && correct(m, "(so)")) {
            tree.desktop = m.body.front();
            stage = Stage::Ready;
            retryAttempts_ = 0;
        } else
            disconnect();
    }
};
AtspiBridge::AtspiBridge(EventLoop& l, ui::SemanticActionDispatcher d)
    : impl_(std::make_unique<Impl>(l, std::move(d))) {
}
AtspiBridge::~AtspiBridge() {
    detachLifetime();
}
bool AtspiBridge::start() {
    stop();
    impl_->live = true;
    return impl_->openSession();
}
bool AtspiBridge::start(int session, int access) {
    stop();
    impl_->injected = access;
    if (session < 0 || access < 0) {
        if (session >= 0)
            close(session);
        stop();
        return false;
    }
    impl_->session.attach(session);
    return impl_->session.fd >= 0;
}
void AtspiBridge::stop() {
    impl_->stop();
}
bool AtspiBridge::active() const {
    return impl_->stage == Stage::Ready;
}
void AtspiBridge::onSnapshot(const Snapshot& s, const ui::SemanticDelta* delta) {
    auto& p = *impl_;
    if (p.access.fd < 0) {
        p.tree.snapshot = s;
        return;
    }
    auto old = p.tree.snapshot;
    p.publishSnapshot(s);
    if (!active() || !old || !s || !delta)
        return;
    Events{p.access, p.tree, *old}.publish(*delta);
}
} // namespace nuski::a11y
