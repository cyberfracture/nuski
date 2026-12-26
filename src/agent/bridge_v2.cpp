// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/visual_diff.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/virtual_list.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace nuski::agent {
namespace {
using namespace detail::bridge;
using namespace ui;
constexpr size_t maxPayload = 256 * 1024;
constexpr auto maxInt = std::numeric_limits<Integer>::max();

size_t estimate(const SemanticDelta& delta) {
    size_t bytes = sizeof(delta) + delta.removed.size() * sizeof(NodeId);
    for (const auto& n : delta.upserts)
        bytes += sizeof(n) + n.children.size() * sizeof(NodeId) + n.semanticId.size() +
                 n.name.size() + n.description.size() + n.value.size() + n.rowKey.size();
    for (const auto& a : delta.announcements) bytes += sizeof(a) + a.title.size() + a.detail.size();
    return bytes;
}

[[noreturn]] void unavailable(const char* reason) {
    throw DetailedFailure{-32002, "NOT_ACTIONABLE", {{"reason", reason}}};
}

[[noreturn]] void stale() {
    throw DetailedFailure{-32005, "STALE", {}};
}

std::optional<NodeId> parseId(View text) {
    NodeId id{};
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, id);
    if (result.ec != std::errc{} || result.ptr != end) return {};
    return id;
}

NodeId unsignedParam(const Json& value) {
    if (auto i = value.getIf<Integer>(); i && *i >= 0) return NodeId(*i);
    if (auto s = value.getIf<std::string>())
        if (auto id = parseId(*s)) return *id;
    throw invalid;
}

const Object& objectParam(const Object& params, const char* key) {
    if (auto p = field(params, key).getIf<Object>()) return *p;
    throw invalid;
}

const A11yNode& requireNode(const SemanticSnapshot& snapshot, NodeId id) {
    if (auto n = snapshot.find(id)) return *n;
    unavailable("not_found");
}

NodeId owner(const SemanticSnapshot& snapshot, const A11yNode& n) {
    auto id = n.id;
    while (isVirtualNodeId(id)) id = requireNode(snapshot, id).parentId;
    return id;
}

Widget* widgetById(Widget& root, NodeId id) {
    if (root.nodeId() == id) return &root;
    for (const auto& child : root.children())
        if (auto found = widgetById(*child, id)) return found;
    return nullptr;
}

Object summary(const A11yNode& n) {
    return {{"nodeId", std::to_string(n.id)}, {"semanticId", n.semanticId},
            {"role", roleName(n.role)}, {"bounds", bounds(n.bounds)}};
}

const A11yNode& byName(const SemanticSnapshot& snapshot, View name) {
    if (name.empty()) throw invalid;
    Array matches;
    const A11yNode* result{};
    for (const auto& n : snapshot.nodes) {
        if (n.semanticId != name) continue;
        result = &n;
        matches.emplace_back(summary(n));
        if (matches.size() == 8) break;
    }
    if (!result) unavailable("not_found");
    if (matches.size() > 1)
        throw DetailedFailure{-32003, "AMBIGUOUS_ID", {{"matches", std::move(matches)}}};
    return *result;
}

bool password(const A11yNode& n) {
    return n.text && n.text->password;
}

bool actionable(const A11yNode& n) {
    return n.states.enabled && n.actions != 0 && !n.clippedBounds.empty();
}

std::uint64_t fingerprint(const A11yNode& n) {
    std::uint64_t hash = 14695981039346656037ull;
    auto mix = [&](unsigned char b) { hash = (hash ^ b) * 1099511628211ull; };
    mix(static_cast<unsigned char>(n.role));
    View path = n.semanticId, name = n.name;
    if (n.role == SemanticRole::TableRow && isVirtualNodeId(n.id) &&
        (n.sensitive || !n.rowKey.empty())) {
        // The final path component and "Row N" caption both encode the position.
        path = path.substr(0, path.rfind('/'));
        name = {};
    }
    for (View s : {path, name, View(n.value), View(n.rowKey)}) {
        for (unsigned char b : s) mix(b);
        mix(0xff);
    }
    const auto& s = n.states;
    for (bool b : {s.enabled, s.focusable, s.focused, s.checked, s.selected, s.expanded, s.pressed})
        mix(b);
    return hash;
}

std::string refName(size_t index) {
    return "e" + std::to_string(index + 1);
}

RefEntry entry(const A11yNode& n, size_t i, NodeId ownerId) {
    return {refName(i), n.id, ownerId, n.semanticId, n.rowKey, n.name, n.role, fingerprint(n),
            n.bounds, n.clippedBounds, actionable(n), n.sensitive, password(n)};
}

struct Privacy {
    bool redact;
    std::vector<std::string> secrets;

    std::string clean(std::string text) const {
        redactString(text, redact, secrets);
        return text;
    }

    std::string name(const A11yNode& n) const {
        if (n.sensitive) return "[redacted]";
        return describeNodeName(n.name, n.value, redact, password(n), secrets);
    }

    std::string value(const A11yNode& n) const {
        if (n.sensitive) return "[redacted]";
        return describeNodeValue(n.value, redact, secrets);
    }

    RefEntry publicRef(RefEntry r) const {
        r.semanticId = clean(r.semanticId);
        r.name = r.sensitive ? "[redacted]" : clean(r.name);
        r.rowKey = clean(r.rowKey);
        return r;
    }
};

struct Options {
    bool aria, only, geometry;
    size_t budget, limit, cursor, depth;

    explicit Options(const Object& p)
        : aria(stringParam(p, "format", "aria") == "aria"),
          only(boolParam(p, "actionableOnly")), geometry(boolParam(p, "geometry")),
          budget(intParam(p, "maxBytes", 256, maxPayload, 8192)),
          limit(intParam(p, "limit", 1, 4096, 4096)),
          cursor(intParam(p, "cursor", 0, maxInt, 0)),
          depth(intParam(p, "maxDepth", 0, maxInt, maxInt)) {
        if (!aria && stringParam(p, "format") != "json") throw invalid;
    }
};

Object nodeJson(const A11yNode& n, const Privacy& policy, size_t index, bool geometry) {
    Array children;
    for (auto id : n.children) children.emplace_back(std::to_string(id));
    Object node{{"nodeId", std::to_string(n.id)}, {"parentId", std::to_string(n.parentId)},
                {"children", std::move(children)}, {"ref", refName(index)},
                {"nodeFingerprint", std::to_string(fingerprint(n))},
                {"semanticId", policy.clean(n.semanticId)}, {"role", roleName(n.role)},
                {"name", policy.name(n)}, {"rowKey", policy.clean(n.rowKey)},
                {"states", states(n.states, !n.clippedBounds.empty())},
                {"textTruncated", n.textTruncated}, {"sensitive", n.sensitive},
                {"actionable", actionable(n)}};
    if (!password(n)) node["value"] = policy.value(n);
    if (!n.description.empty() || n.sensitive)
        node["description"] = n.sensitive ? "[redacted]" : policy.clean(n.description);
    if (geometry) {
        node["bounds"] = bounds(n.bounds);
        node["clippedBounds"] = bounds(n.clippedBounds);
    }
    return node;
}

std::string attribute(const std::string& text) {
    if (text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-./@") ==
        std::string::npos) return text;
    return Json(text).serialize();
}

std::string flags(const A11yNode& n) {
    std::string out;
    if (!n.states.enabled) out += " disabled";
    if (n.states.checked) out += " checked";
    if (n.states.selected) out += " selected";
    if (n.states.expanded) out += " expanded";
    if (n.states.focused) out += " focused";
    if (n.textTruncated) out += " truncated";
    if (n.sensitive) out += " sensitive";
    return out;
}

std::string ariaLine(const A11yNode& n, const Privacy& policy, size_t index, size_t depth,
                     bool geometry) {
    auto line = std::string(depth * 2, ' ') + "- " + std::string(roleName(n.role)) + " " +
                Json(policy.name(n)).serialize() + " [ref=" + refName(index) +
                " id=" + attribute(policy.clean(n.semanticId)) + flags(n);
    if (!n.rowKey.empty()) line += " rowKey=" + attribute(policy.clean(n.rowKey));
    if (!password(n) && !n.value.empty()) line += " val=" + Json(policy.value(n)).serialize();
    line += "]";
    auto b = n.bounds;
    if (geometry) line += " " + Json(Array{b.x, b.y, b.width, b.height}).serialize();
    return line + "\n";
}

struct Page {
    const Options& options;
    const Privacy& policy;
    std::string text{};
    Array nodes{};
    size_t used{}, eligible{}, emitted{};
    bool full{};

    bool append(const A11yNode& n, size_t i, size_t depth) {
        if (options.aria) {
            auto line = ariaLine(n, policy, i, depth, options.geometry);
            size_t bytes = Json(line).serialize().size() - 2;
            if (bytes > options.budget - used) return false;
            used += bytes;
            text += line;
        } else {
            Json item(nodeJson(n, policy, i, options.geometry));
            size_t bytes = item.serialize().size() + (nodes.empty() ? 2 : 1);
            if (bytes > options.budget - used) return false;
            used += bytes;
            nodes.push_back(std::move(item));
        }
        return true;
    }

    void visit(const A11yNode& n, size_t i, size_t depth) {
        if (depth > options.depth || (options.only && !actionable(n))) return;
        if (eligible++ < options.cursor || full) return;
        full = emitted == options.limit || !append(n, i, depth);
        if (!full) ++emitted;
    }

    Object finish(const SemanticSnapshot& snapshot, Integer state) {
        auto cursor = std::min(options.cursor, eligible) + emitted;
        Object result{{"windowGeneration", Integer(snapshot.windowGeneration)},
                      {"snapshotRevision", Integer(snapshot.revision)}, {"stateRevision", state},
                      {"format", options.aria ? "aria" : "json"},
                      {"refCount", Integer(snapshot.nodes.size())}, {"omitted", Integer(eligible - cursor)}};
        if (options.aria) result["text"] = std::move(text);
        else result["nodes"] = std::move(nodes);
        // A single oversized node cannot be split. Always advance the cursor.
        if (full) result["nextCursor"] = Integer(cursor + (emitted == 0));
        return result;
    }
};

const RefEntry& lookup(const std::vector<RefEntry>& refs, View ref) {
    auto it = std::ranges::find(refs, ref, &RefEntry::ref);
    if (it == refs.end()) unavailable("unknown_ref");
    return *it;
}

[[noreturn]] void moved(const RefEntry& old, NodeId resolved) {
    throw DetailedFailure{-32010, "ROW_MOVED",
                          {{"rowKey", old.rowKey}, {"expectedNodeId", std::to_string(old.nodeId)},
                           {"resolvedNodeId", std::to_string(resolved)}}};
}

const A11yNode& referencedNode(const SemanticSnapshot& snapshot, const RefEntry& r) {
    auto node = snapshot.find(r.nodeId);
    if (!r.rowKey.empty() && (!node || node->rowKey != r.rowKey)) {
        for (const auto& n : snapshot.nodes)
            if (n.role != SemanticRole::TableCell && n.rowKey == r.rowKey && owner(snapshot, n) == r.ownerNodeId)
                moved(r, n.id);
        unavailable("row_not_visible");
    }
    if (!node) unavailable("not_found");
    return *node;
}

NodeId subtree(const SemanticSnapshot& snapshot, const Object& p, const std::vector<RefEntry>& refs) {
    if (p.contains("rootRef")) {
        if (p.contains("rootId")) throw invalid;
        return referencedNode(snapshot, lookup(refs, stringParam(p, "rootRef"))).id;
    }
    if (!p.contains("rootId")) return snapshot.rootId;
    const auto& id = field(p, "rootId");
    if (auto s = id.getIf<std::string>()) {
        auto parsed = parseId(*s);
        if (!parsed || !snapshot.find(*parsed)) return byName(snapshot, *s).id;
    }
    return requireNode(snapshot, unsignedParam(id)).id;
}

// A subtree occupies a contiguous range in the canonical preorder.
void paginate(Page& page, const SemanticSnapshot& snapshot, NodeId root) {
    std::vector<NodeId> path;
    for (size_t i = 0; i < snapshot.nodes.size(); ++i) {
        const auto& n = snapshot.nodes[i];
        if (path.empty() && n.id != root) continue;
        while (!path.empty() && path.back() != n.parentId) path.pop_back();
        if (path.empty() && n.id != root) break;
        page.visit(n, i, path.size());
        path.push_back(n.id);
    }
}
} // namespace

namespace {
using PrivateRows = std::unordered_map<NodeId, std::string>;

std::string privateTableKey(const TableView& table, const A11yNode& row) {
    const auto revision = table.modelRevision();
    auto key = table.rowKey(static_cast<std::uint32_t>(row.id));
    if (revision != table.modelRevision() || key.empty()) stale();
    return key;
}
} // namespace

struct AgentBridge::Journal final : SemanticSnapshotObserver {
    // Sensitive table identities belong only to the current reference set.
    // Keep them out of accessibility snapshots, public refs and diagnostics.
    PrivateRows privateRows;
    std::shared_ptr<const SemanticSnapshot> baselineSnapshot_;
    std::vector<SemanticDelta> deltas;
    size_t bytes{};
    NodeId root;

    explicit Journal(NodeId id) : root(id) {}

    void reset(const std::shared_ptr<const SemanticSnapshot>& snapshot) {
        baselineSnapshot_ = snapshot;
        deltas.clear();
        bytes = 0;
    }

    bool canAppend(const SemanticDelta& delta, size_t size) const {
        auto previous = deltas.empty() ? baselineSnapshot_->revision : deltas.back().nextRevision;
        return previous == delta.baseRevision && deltas.size() < 8 && size <= maxPayload - bytes;
    }

    void onSnapshot(const std::shared_ptr<const SemanticSnapshot>& snapshot,
                    const SemanticDelta* delta) override {
        if (snapshot->rootId && snapshot->rootId != root) return reset(nullptr);
        if (!delta || !baselineSnapshot_ ||
            snapshot->windowGeneration != baselineSnapshot_->windowGeneration) return reset(snapshot);
        auto size = estimate(*delta);
        if (!canAppend(*delta, size)) return reset(snapshot);
        deltas.push_back(*delta);
        bytes += size;
    }
};

AgentBridge::AgentBridge(ui::Widget& root, ui::UiContext& context, unsigned width, unsigned height,
                         bool redactValues)
    : root_(root), context_(context), redact_(redactValues),
      journal_(std::make_unique<Journal>(root.nodeId())),
      checkpoints_(std::make_unique<CheckpointStore>()) {
    if (!configureViewport(width, height, 1.0f))
        throw std::invalid_argument("Invalid agent viewport");
    context_.addSemanticSnapshotObserver(journal_.get());
}

AgentBridge::~AgentBridge() {
    context_.removeSemanticSnapshotObserver(journal_.get());
    if (a11yObserver_) context_.removeAccessibilityObserver(a11yObserver_.get());
}

std::vector<RefEntry> AgentBridge::currentRefs() const {
    Privacy policy{redact_, collectSecrets()};
    std::vector<RefEntry> result;
    result.reserve(refs_.size());
    for (const auto& r : refs_) result.push_back(policy.publicRef(r));
    return result;
}

std::optional<RefEntry> AgentBridge::findRef(std::string_view ref) const {
    auto it = std::ranges::find(refs_, ref, &RefEntry::ref);
    if (it == refs_.end()) return {};
    return Privacy{redact_, collectSecrets()}.publicRef(*it);
}

Object AgentBridge::cmdTreeSnapshot(const Object& params) {
    refresh();
    return projectSnapshot(params);
}

Object AgentBridge::projectSnapshot(const Object& params) {
    Options options(params);
    const auto& snapshot = *committedSnapshot_;
    if (params.contains("rootRef") && refGeneration_ != snapshot.windowGeneration) stale();
    auto root = subtree(snapshot, params, refs_);
    Privacy policy{redact_, collectSecrets()};
    Page page{options, policy};
    paginate(page, snapshot, root);
    publishRefs();
    return page.finish(snapshot, revision_);
}

void AgentBridge::publishRefs() {
    const auto& snapshot = *committedSnapshot_;
    Privacy policy{redact_, collectSecrets()};
    std::vector<RefEntry> refs;
    PrivateRows privateRows;
    refs.reserve(snapshot.nodes.size());
    NodeId widget{};
    for (const auto& n : snapshot.nodes) {
        if (!isVirtualNodeId(n.id)) widget = n.id;
        auto r = entry(n, refs.size(), isVirtualNodeId(n.id) ? widget : 0);
        if (r.ownerNodeId && n.sensitive && n.role == SemanticRole::TableRow) {
            if (auto table = dynamic_cast<TableView*>(widgetById(root_, widget)))
                privateRows.emplace(n.id, privateTableKey(*table, n));
        }
        r.name = policy.name(n);
        refs.push_back(std::move(r));
    }
    journal_->privateRows = std::move(privateRows);
    refs_ = std::move(refs);
    refGeneration_ = snapshot.windowGeneration;
}

namespace {
struct IndexedNode {
    const A11yNode* node{};
    size_t index{};
};

// Replay pointers into the pinned baseline and journal, without copying a second tree.
struct BaseTree {
    std::unordered_map<NodeId, IndexedNode> nodes;
    NodeId focus{};
    std::unordered_set<NodeId> touched;

    BaseTree(const SemanticSnapshot& snapshot, const std::vector<SemanticDelta>& journal,
             std::uint64_t since) : focus(snapshot.focusedId) {
        for (const auto& node : snapshot.nodes) nodes[node.id].node = &node;
        for (const auto& delta : journal) replay(delta, since);
        for (auto& [id, item] : nodes)
            if (!item.node->parentId) indexFrom(id);
    }

    void replay(const SemanticDelta& delta, std::uint64_t since) {
        if (delta.nextRevision > since) {
            for (const auto& node : delta.upserts) touched.insert(node.id);
            return;
        }
        for (auto id : delta.removed) nodes.erase(id);
        for (const auto& node : delta.upserts) nodes[node.id].node = &node;
        if (delta.focusedId) focus = *delta.focusedId;
    }

    bool untouched(NodeId id, size_t index, const decltype(nodes)::node_type& prior) const {
        return prior && prior.mapped().index == index && !touched.contains(id);
    }

    void indexFrom(NodeId root) {
        size_t index{};
        std::vector<NodeId> stack{root};
        while (!stack.empty()) {
            auto& item = nodes.at(stack.back());
            stack.pop_back();
            item.index = index++;
            auto& children = item.node->children;
            stack.insert(stack.end(), children.rbegin(), children.rend());
        }
    }
};

Array announcements(const std::vector<SemanticDelta>& journal, NodeId since, const Privacy& policy) {
    Array result;
    for (const auto& delta : journal) {
        if (delta.nextRevision <= since) continue;
        for (const auto& a : delta.announcements)
            result.emplace_back(Object{{"sourceId", std::to_string(a.sourceId)}, {"polite", a.polite},
                                       {"title", policy.clean(a.title)},
                                       {"detail", describeNodeValue(a.detail, policy.redact,
                                                                    policy.secrets)}});
    }
    return result;
}

bool unchanged(const IndexedNode& old, const Json& item, const Privacy& policy, bool only) {
    if (only && !actionable(*old.node)) return false;
    return item == Json(nodeJson(*old.node, policy, old.index, true));
}

bool collectChanges(BaseTree& base, const SemanticSnapshot& current, const Privacy& policy,
                    bool only, Array& upserts) {
    size_t bytes{};
    for (size_t i = 0; i < current.nodes.size(); ++i) {
        const auto& n = current.nodes[i];
        if (only && !actionable(n)) continue;
        auto prior = base.nodes.extract(n.id);
        if (base.untouched(n.id, i, prior)) continue;
        Json item(nodeJson(n, policy, i, true));
        if (prior && unchanged(prior.mapped(), item, policy, only)) continue;
        bytes += item.serialize().size();
        if (bytes > maxPayload) return false;
        upserts.push_back(std::move(item));
    }
    return true;
}

Object changes(BaseTree& base, const SemanticSnapshot& current, const Privacy& policy,
               bool only, NodeId since, Array alerts) {
    Array upserts, removed;
    if (!collectChanges(base, current, policy, only, upserts)) return {};
    for (const auto& [id, item] : base.nodes)
        if (!only || actionable(*item.node)) removed.emplace_back(std::to_string(id));
    Object result{{"resync", false}, {"windowGeneration", Integer(current.windowGeneration)},
                  {"baseRevision", Integer(since)}, {"nextRevision", Integer(current.revision)},
                  {"upserts", std::move(upserts)}, {"removed", std::move(removed)},
                  {"announcements", std::move(alerts)}};
    if (base.focus != current.focusedId) result["focusedId"] = std::to_string(current.focusedId);
    return result;
}
} // namespace

Object AgentBridge::cmdTreeDiff(const Object& params) {
    refresh();
    return projectDiff(params);
}

Object AgentBridge::projectDiff(const Object& params) {
    Options options(params);
    const auto& current = *committedSnapshot_;
    const auto& baseline = journal_->baselineSnapshot_;
    auto since = intParam(params, "sinceRevision", std::numeric_limits<Integer>::min(), maxInt, -1);
    if (baseline && baseline->windowGeneration == current.windowGeneration &&
        since >= Integer(baseline->revision) && since <= Integer(current.revision)) {
        Privacy policy{redact_, collectSecrets()};
        BaseTree base(*baseline, journal_->deltas, since);
        auto result = changes(base, current, policy, options.only, since,
                              announcements(journal_->deltas, since, policy));
        if (!result.empty() && Json(result).serialize().size() <= options.budget) {
            publishRefs();
            return result;
        }
    }
    return {{"resync", true}, {"windowGeneration", Integer(current.windowGeneration)},
            {"snapshotRevision", Integer(current.revision)}, {"snapshot", projectSnapshot(params)}};
}

namespace {
Object dimensions(SizeF size) {
    auto finite = [](float v) { return std::isfinite(v) ? Json(v) : Json{}; };
    return {{"width", finite(size.width)}, {"height", finite(size.height)}};
}

Json parentInfo(const SemanticSnapshot& snapshot, const A11yNode& n, Widget& root,
                const Privacy& policy) {
    auto parent = snapshot.find(n.parentId);
    if (!parent) return {};
    Object result{{"nodeId", std::to_string(parent->id)}, {"semanticId", policy.clean(parent->semanticId)},
                  {"role", roleName(parent->role)}, {"layoutKind", "Widget"}};
    auto w = widgetById(root, parent->id);
    if (auto flex = dynamic_cast<FlexBox*>(w)) {
        result["layoutKind"] = "FlexBox";
        result["direction"] = flex->direction == Direction::Row ? "row" : "column";
        result["gap"] = flex->gap;
        result["padding"] = flex->padding;
        result["wrap"] = flex->wrap;
    } else if (auto grid = dynamic_cast<GridBox*>(w)) {
        result["layoutKind"] = "GridBox";
        result["columns"] = Integer(grid->columns().size());
        result["rows"] = Integer(grid->rows().size());
        result["gap"] = grid->gap;
        result["padding"] = 0;
    }
    return result;
}

Object clipping(const SemanticSnapshot& snapshot, const A11yNode& n, const Privacy& policy) {
    auto b = n.bounds;
    float x = std::max(0.f, b.width - n.clippedBounds.width);
    float y = std::max(0.f, b.height - n.clippedBounds.height);
    Object result{{"clipped", x > 0 || y > 0}, {"overflowX", x}, {"overflowY", y}};
    if (!x && !y) return result;
    for (auto p = snapshot.find(n.parentId); p; p = snapshot.find(p->parentId)) {
        auto overlap = b.intersected(p->bounds);
        if (overlap.width == b.width && overlap.height == b.height) continue;
        result["clippedByNodeId"] = std::to_string(p->id);
        result["clippedBySemanticId"] = policy.clean(p->semanticId);
        break;
    }
    return result;
}

Object paintInfo(const UiContext& ctx, const gfx::DrawList& frame, NodeId id) {
    Integer count{}, glyphs{}, tag{};
    for (const auto& prim : frame.prims()) {
        auto key = ctx.frameSemanticId(prim.semantic_id);
        if (!key || key->nodeId != id) continue;
        tag = prim.semantic_id;
        ++count;
        if (gfx::PrimKind(prim.kind) == gfx::PrimKind::GlyphMask) ++glyphs;
    }
    return {{"primCount", count}, {"glyphPrimCount", glyphs}, {"drawTag", tag}};
}

const A11yNode& identify(const SemanticSnapshot& snapshot, const Object& p,
                         const std::vector<RefEntry>& refs) {
    if (p.size() != 1) throw invalid;
    if (p.contains("ref")) return referencedNode(snapshot, lookup(refs, stringParam(p, "ref")));
    if (p.contains("nodeId")) return requireNode(snapshot, unsignedParam(field(p, "nodeId")));
    return byName(snapshot, stringParam(p, "semanticId"));
}

std::string matchingRef(const std::vector<RefEntry>& refs, const A11yNode& node) {
    for (const auto& r : refs)
        if (r.nodeId == node.id && r.rowKey == node.rowKey) return r.ref;
    return {};
}
} // namespace

Object AgentBridge::cmdNodeInspect(const Object& p) {
    refresh();
    const auto& snapshot = *committedSnapshot_;
    if (p.contains("ref") && refGeneration_ != snapshot.windowGeneration) stale();
    const auto& n = identify(snapshot, p, refs_);
    if (refs_.empty()) publishRefs();
    auto w = widgetById(root_, owner(snapshot, n));
    if (!w) unavailable("not_found");
    Privacy policy{redact_, collectSecrets()};
    auto result = summary(n);
    result["semanticId"] = policy.clean(n.semanticId);
    result["ref"] = matchingRef(refs_, n);
    result["nodeFingerprint"] = std::to_string(fingerprint(n));
    result["rowKey"] = policy.clean(n.rowKey);
    result["visible"] = !n.clippedBounds.empty();
    result["interactive"] = w->interactive();
    result["textTruncated"] = n.textTruncated;
    result["sensitive"] = n.sensitive;
    result["direction"] = w->resolvedDirection() == LayoutDirection::Rtl ? "rtl" : "ltr";
    result["clippedBounds"] = bounds(n.clippedBounds);
    result["preferred"] = dimensions(w->preferred);
    result["minSize"] = dimensions(w->minSize);
    result["maxSize"] = dimensions(w->maxSize);
    result["parent"] = parentInfo(snapshot, n, root_, policy);
    result["clipping"] = clipping(snapshot, n, policy);
    result["paint"] = paintInfo(context_, frame_, n.id);
    return result;
}

namespace {
using Action = SemanticAction;

Action parseAction(View name) {
    static constexpr std::pair<View, Action> names[]{
        {"click", Action::Click}, {"doubleClick", Action::Click}, {"hover", Action::None},
        {"focus", Action::Focus}, {"type", Action::None}, {"setValue", Action::SetValue},
        {"key", Action::None}, {"scroll", Action::None}, {"select", Action::Select},
        {"toggle", Action::Toggle}, {"expand", Action::Expand}, {"collapse", Action::Collapse},
        {"increment", Action::Increment}, {"decrement", Action::Decrement},
        {"scrollIntoView", Action::ScrollIntoView}};
    for (auto [key, value] : names)
        if (key == name) return value;
    throw invalid;
}

void validateNodeTarget(const Object& target) {
    if (target.contains("nodeId")) {
        unsignedParam(field(target, "nodeId"));
        return;
    }
    auto key = target.contains("ref") ? "ref" : "semanticId";
    if (stringParam(target, key).empty()) throw invalid;
}

// Reject mixed selectors before consulting the generation of a published ref.
void validateTarget(const Object& target) {
    if (target.size() == 1) return validateNodeTarget(target);
    if (target.size() != 2) throw invalid;
    if (target.contains("x")) {
        number(field(target, "x"));
        number(field(target, "y"));
        return;
    }
    if (stringParam(target, "rowKey").empty()) throw invalid;
    if (target.contains("ownerNodeId")) unsignedParam(field(target, "ownerNodeId"));
    else if (stringParam(target, "ownerSemanticId").empty()) throw invalid;
}

struct Intent {
    const Object& params;
    const Object& target;
    Object expect;
    View name, mode;
    Action action;
    bool reveal, settle, diff, allowMove, allowChange;
    std::optional<View> expectedRowKey;
    std::optional<std::uint64_t> expectedFingerprint;

    explicit Intent(const Object& p)
        : params(p), target(objectParam(p, "target")),
          expect(p.contains("expect") ? objectParam(p, "expect") : Object{}),
          name(stringParam(p, "action")), mode(stringParam(p, "mode", "pointer")),
          action(parseAction(name)),
          reveal(boolParam(p, "scrollIntoView") || action == Action::ScrollIntoView),
          settle(boolParam(p, "settle", true)), diff(boolParam(p, "includeDiff")),
          allowMove(boolParam(expect, "allowRowMove")),
          allowChange(boolParam(expect, "allowContentChange")) {
        if (mode != "pointer" && mode != "semantic") throw invalid;
        validateTarget(target);
        if (expect.contains("rowKey")) expectedRowKey = stringParam(expect, "rowKey");
        if (expect.contains("nodeFingerprint"))
            expectedFingerprint = unsignedParam(field(expect, "nodeFingerprint"));
        validateArgs();
    }

    void validateArgs() const {
        parseButton(params);
        parseMods(params);
        if (name == "key" || name == "type") keyboard(name == "key" ? "input.key" : "input.type", params);
        if (name == "scroll") {
            if (!params.contains("deltaX") && !params.contains("deltaY")) throw invalid;
            coordinate(params, "deltaX", 0);
            coordinate(params, "deltaY", 0);
        }
        if (name == "setValue" && !field(params, "value").getIf<std::string>())
            number(field(params, "value"));
    }

    bool needsProbe() const {
        if (action == Action::ScrollIntoView) return false;
        return mode == "pointer" || name == "hover" || name == "scroll" || name == "doubleClick";
    }

    void checkVersion(const SemanticSnapshot& s, Integer state, NodeId refGeneration) const {
        if (target.contains("ref") && refGeneration != s.windowGeneration) stale();
        if (intParam(expect, "windowGeneration", 0, maxInt, Integer(s.windowGeneration)) !=
            Integer(s.windowGeneration)) stale();
        if (intParam(expect, "revision", 0, maxInt, state) != state) stale();
    }
};

[[noreturn]] void mismatch(NodeId id) {
    throw DetailedFailure{-32011, "CONTENT_MISMATCH", {{"nodeId", std::to_string(id)}}};
}

struct Row {
    NodeId id{};
    size_t index{};
};

Row indexedRow(const Widget& owner, size_t slot, size_t index) {
    if (slot > UINT32_MAX) return {};
    return {makeVirtualNodeId(owner.virtualOwnerSlot(), static_cast<std::uint32_t>(slot)), index};
}

// Tree IDs count collapsed descendants, but scrolling uses the visible flat index.
bool treeSlot(const std::vector<TreeView::Node>& nodes, View key, size_t& slot) {
    for (const auto& n : nodes) {
        if (n.id == key) return true;
        ++slot;
        if (treeSlot(n.children, key, slot)) return true;
    }
    return false;
}

Row findTreeRow(TreeView& tree, View key) {
    const auto& rows = tree.visibleRows();
    auto it = std::ranges::find(rows, key, &TreeView::FlatRow::id);
    size_t slot{};
    if (it == rows.end() || !treeSlot(tree.roots(), key, slot)) return {};
    return indexedRow(tree, slot, size_t(it - rows.begin()));
}

Row modelRow(Widget& w, View key) {
    if (auto tree = dynamic_cast<TreeView*>(&w)) return findTreeRow(*tree, key);
    if (auto list = dynamic_cast<VirtualList*>(&w)) {
        auto& items = list->items();
        auto it = std::ranges::find(items, key, &VirtualList::Item::key);
        if (it == items.end()) return {};
        size_t i = it - items.begin();
        return indexedRow(w, i, i);
    }
    if (auto table = dynamic_cast<TableView*>(&w)) {
        for (size_t i = 0; i < table->rowCount(); ++i)
            if (table->rowKey(i) == key) return indexedRow(w, i, i);
    }
    return {};
}

void revealRow(Widget& w, Row row) {
    if (auto list = dynamic_cast<VirtualList*>(&w))
        list->revealItem(row.index);
    if (auto table = dynamic_cast<TableView*>(&w))
        table->revealRow(row.index);
    if (auto tree = dynamic_cast<TreeView*>(&w))
        tree->revealIndex(row.index);
}

float displacement(float start, float end, float low, float high) {
    if (start < low) return start - low;
    return std::max(0.f, end - high);
}

void revealAncestors(Widget& target) {
    for (auto parent = target.parent(); parent; parent = parent->parent()) {
        auto scroll = dynamic_cast<ScrollArea*>(parent);
        if (!scroll) continue;
        auto b = target.bounds;
        auto v = scroll->bounds;
        scroll->scrollTo(scroll->offset() + displacement(b.y, b.bottom(), v.y, v.bottom()));
        scroll->scrollToX(scroll->offsetX() + displacement(b.x, b.right(), v.x, v.right()));
    }
}

Widget& enabledWidget(Widget& root, NodeId id) {
    auto w = widgetById(root, id);
    if (!w) unavailable("not_found");
    if (!w->interactive()) unavailable("disabled");
    if (!w->within(*root.focusScope())) unavailable("outside_focus_scope");
    return *w;
}

struct Destination {
    NodeId id{};
    NodeId widget{};
    std::string key{};
    std::optional<RefEntry> ref{};
    float x{}, y{};
    bool privateRow{};

    bool matchesKey(const A11yNode& n, const Widget& w) const {
        if (!privateRow) return n.rowKey == key;
        auto table = dynamic_cast<const TableView*>(&w);
        return table && n.sensitive && n.role == SemanticRole::TableRow &&
               n.parentId == widget && privateTableKey(*table, n) == key;
    }

    void checkRowKey(const A11yNode& n, const Widget& w, const Intent& intent) const {
        if (!key.empty() && !matchesKey(n, w)) mismatch(n.id);
        if (intent.expectedRowKey && *intent.expectedRowKey != n.rowKey) mismatch(n.id);
    }

    void checkContent(const A11yNode& n, const Widget& w, const Intent& intent) const {
        checkRowKey(n, w, intent);
        if (intent.expectedFingerprint && *intent.expectedFingerprint != fingerprint(n)) mismatch(n.id);
        if (ref && !intent.allowChange && ref->fingerprint != fingerprint(n)) mismatch(n.id);
    }

    const A11yNode* visibleRow(const SemanticSnapshot& s, const Widget& w) const {
        auto n = s.find(id);
        if (n && !privateRow && n->rowKey == key && owner(s, *n) == widget) return n;
        const A11yNode* match{};
        for (const auto& row : s.nodes) {
            if (row.role == SemanticRole::TableCell || !matchesKey(row, w) || owner(s, row) != widget) continue;
            if (match) unavailable("ambiguous_row_key");
            match = &row;
        }
        return match;
    }

    void checkMove(NodeId next, const Intent& intent) const {
        if (ref && next != ref->nodeId && !intent.allowMove) moved(*ref, next);
    }

    void resolveKey(const SemanticSnapshot& s, Widget& w, const Intent& intent) {
        if (auto n = visibleRow(s, w)) {
            checkMove(n->id, intent);
            id = n->id;
            if (!intent.reveal || !n->clippedBounds.empty()) return;
        }
        if (privateRow && !intent.reveal) unavailable("row_not_visible");
        Row row = modelRow(w, key);
        if (!row.id) unavailable("row_not_found");
        checkMove(row.id, intent);
        if (!intent.reveal) unavailable("outside_clipped_bounds");
        id = row.id;
        revealRow(w, row);
    }

    void probe(Widget& root, Widget& w, const SemanticSnapshot& s, const Intent& intent,
               const std::vector<RefEntry>& refs) {
        const auto& n = requireNode(s, id);
        checkContent(n, w, intent);
        auto b = n.clippedBounds;
        if (b.empty()) unavailable("outside_clipped_bounds");
        if (!intent.needsProbe()) return;
        x = coordinate(intent.target, "x", b.x + b.width / 2);
        y = coordinate(intent.target, "y", b.y + b.height / 2);
        if (!contains(b, x, y)) unavailable("outside_clipped_bounds");
        auto hit = root.hitTest(x, y);
        if (hit == &w) return;
        if (intent.name == "scroll" && hit && hit->within(w)) return;
        occluded(s, hit, refs);
    }

    [[noreturn]] void occluded(const SemanticSnapshot& s, Widget* hit,
                              const std::vector<RefEntry>& refs) const {
        Object by;
        if (auto n = hit ? s.find(hit->nodeId()) : nullptr) {
            by = summary(*n);
            by["ref"] = matchingRef(refs, *n);
        }
        throw DetailedFailure{-32004, "OCCLUDED", {{"occludedBy", std::move(by)},
                              {"probedPoint", Object{{"x", x}, {"y", y}}}}};
    }
};

NodeId ownerTarget(const SemanticSnapshot& s, const Object& target) {
    if (target.contains("ownerNodeId")) return unsignedParam(field(target, "ownerNodeId"));
    return byName(s, stringParam(target, "ownerSemanticId")).id;
}

Destination destination(Widget& root, const SemanticSnapshot& s, const Object& t,
                        const std::vector<RefEntry>& refs, const PrivateRows& privateRows) {
    Destination dest;
    if (t.contains("rowKey")) {
        dest.key = stringParam(t, "rowKey");
        dest.widget = ownerTarget(s, t);
    } else if (t.contains("ref")) {
        dest.ref = lookup(refs, stringParam(t, "ref"));
        dest.id = dest.ref->nodeId;
        dest.widget = dest.ref->ownerNodeId ? dest.ref->ownerNodeId : dest.id;
        dest.key = dest.ref->rowKey;
        if (auto it = privateRows.find(dest.id); it != privateRows.end()) {
            dest.privateRow = true;
            dest.key = it->second;
        }
    } else if (t.contains("x")) {
        auto w = root.hitTest(number(field(t, "x")), number(field(t, "y")));
        if (!w) unavailable("not_found");
        dest.id = dest.widget = w->nodeId();
    } else {
        const auto& n = identify(s, t, refs);
        dest.id = n.id;
        dest.widget = owner(s, n);
        dest.key = n.rowKey;
    }
    return dest;
}

bool semantic(Widget& root, UiContext& ctx, const A11yNode& n, const SemanticSnapshot& s,
              const Intent& intent) {
    SemanticActionRequest req;
    req.windowGeneration = s.windowGeneration;
    req.expectedRevision = s.revision;
    req.targetId = n.id;
    req.action = intent.action;
    if (req.action == Action::Click && isVirtualNodeId(n.id)) req.action = Action::Select;
    if (req.action == Action::SetValue) {
        const auto& value = field(intent.params, "value");
        if (n.range) req.numberArg = number(value);
        else req.stringArg = stringParam(intent.params, "value");
    }
    return ctx.dispatchSemanticAction(root, req);
}

bool pointerClick(Widget& root, UiContext& ctx, Widget& target, const Destination& d, const Intent& intent) {
    if (auto* b = dynamic_cast<Button*>(&target); b && b->loading()) unavailable("loading");
    auto button = parseButton(intent.params);
    auto mods = parseMods(intent.params);
    std::uint8_t count = intent.name == "doubleClick" ? 2 : 1;
    if (!ctx.dispatch(root, PointerButtonEvent{d.x, d.y, button, true, mods, count})) return false;
    ctx.dispatch(root, PointerButtonEvent{d.x, d.y, button, false, mods, count});
    return true;
}

bool dispatchInput(Widget& root, UiContext& ctx, Widget& w, const Destination& d, const Intent& intent) {
    const auto& p = intent.params;
    auto mods = parseMods(p);
    if (intent.name == "hover") {
        ctx.dispatch(root, PointerMoveEvent{d.x, d.y, mods});
        return true;
    }
    if (intent.name == "scroll")
        return ctx.dispatch(root, ScrollEvent{d.x, d.y, coordinate(p, "deltaX", 0),
                                              coordinate(p, "deltaY", 0), mods});
    auto event = keyboard(intent.name == "key" ? "input.key" : "input.type", p);
    if (!w.states.focusable) unavailable("not_focusable");
    ctx.focus(&w);
    if (ctx.focused() != &w) unavailable("focus_rejected");
    return ctx.dispatch(root, event);
}

bool dispatch(Widget& root, UiContext& ctx, Widget& w, const Destination& d,
              const Intent& intent, const SemanticSnapshot& snapshot) {
    if (intent.action == Action::ScrollIntoView) return true;
    if (intent.action == Action::None) return dispatchInput(root, ctx, w, d, intent);
    if (intent.needsProbe() && intent.action == Action::Click)
        return pointerClick(root, ctx, w, d, intent);
    return semantic(root, ctx, requireNode(snapshot, d.id), snapshot, intent);
}

Object revisions(const SemanticSnapshot& snapshot, Integer state) {
    return {{"windowGeneration", Integer(snapshot.windowGeneration)},
            {"snapshotRevision", Integer(snapshot.revision)}, {"stateRevision", state}};
}
} // namespace

Object AgentBridge::cmdAgentAct(const Object& p) {
    Intent intent(p);
    refresh();
    auto start = committedSnapshot_;
    intent.checkVersion(*start, revision_, refGeneration_);
    auto before = revisions(*start, revision_);
    auto d = destination(root_, *start, intent.target, refs_, journal_->privateRows);
    auto& initial = enabledWidget(root_, d.widget);
    if (!d.key.empty()) d.resolveKey(*start, initial, intent);
    if (intent.reveal) {
        if (auto n = start->find(d.id)) d.checkContent(*n, initial, intent);
        revealAncestors(initial);
        refresh();
        if (start->windowGeneration != committedSnapshot_->windowGeneration) stale();
    }
    auto& w = enabledWidget(root_, d.widget);
    auto current = committedSnapshot_;
    d.probe(root_, w, *current, intent, refs_);
    if (!dispatch(root_, context_, w, d, intent, *current)) unavailable("unhandled");
    refresh(true);
    if (intent.settle && !settle()) throw Failure{-32006, "NOT_SETTLED"};
    auto result = revisions(*committedSnapshot_, revision_);
    result["after"] = revisions(*committedSnapshot_, revision_);
    result["before"] = std::move(before);
    result["applied"] = true;
    result["dispatched"] = true;
    result["mode"] = intent.mode;
    result["action"] = intent.name;
    if (intent.diff) result["diff"] = projectDiff({{"sinceRevision", Integer(start->revision)}});
    return result;
}

} // namespace nuski::agent
