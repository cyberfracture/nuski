// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/a11y_observer.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace nuski::ui {
namespace detail {

struct RecycleBudget {
    std::size_t links{16384}, bytes{1024 * 1024};

    void clear(std::string& text, bool sensitive) noexcept {
        if (sensitive) window::detail::wipeString(text);
        else text.clear();
        if (text.capacity() > std::min<std::size_t>(bytes, 4096)) std::string{}.swap(text);
        else bytes -= text.capacity();
    }

    void reset(A11yNode& node) noexcept {
        const bool sensitive = node.sensitive || (node.text && node.text->password);
        clear(node.semanticId, sensitive);
        clear(node.name, sensitive);
        clear(node.description, sensitive);
        clear(node.value, sensitive);
        clear(node.rowKey, sensitive);
        if (node.tableCell && sensitive) window::detail::wipeString(node.tableCell->headerText);
        if (node.children.capacity() > links) std::vector<NodeId>{}.swap(node.children);
        links -= node.children.capacity();
        node.children.clear();
        // snapshotWidget overwrites the remaining fields, even for the root.
        node.parentId = kInvalidNodeId;
        node.level = node.posInSet = node.setSize = 0;
        node.text.reset();
        node.range.reset();
        node.tableCell.reset();
    }
};

// Only the last reader returns storage. A platform observer can outlive the
// context and release its immutable snapshot from another thread.
struct SnapshotPool {
    std::array<std::atomic<SemanticSnapshot*>, 4> spares{};
    ~SnapshotPool() {
        for (auto& slot : spares) delete slot.load();
    }

    SemanticSnapshot* take() {
        for (auto& slot : spares)
            if (auto* snapshot = slot.exchange(nullptr)) return snapshot;
        return new SemanticSnapshot;
    }

    void recycle(SemanticSnapshot* snapshot) noexcept {
        RecycleBudget budget;
        for (auto& node : snapshot->nodes) budget.reset(node);
        if (snapshot->nodes.capacity() <= 8192) {
            for (auto& slot : spares) {
                SemanticSnapshot* empty = nullptr;
                if (slot.compare_exchange_strong(empty, snapshot)) return;
            }
        }
        delete snapshot;
    }
};
} // namespace detail
namespace {
std::shared_ptr<SemanticSnapshot> acquire(const std::shared_ptr<detail::SnapshotPool>& pool) {
    auto* next = pool->take();
    return {next, [pool](SemanticSnapshot* s) { pool->recycle(s); }};
}


bool eqFloat(float a, float b) noexcept {
    return !std::isnan(a) && std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

bool eqRect(RectF a, RectF b) noexcept {
    return eqFloat(a.x, b.x) && eqFloat(a.y, b.y) &&
           eqFloat(a.width, b.width) && eqFloat(a.height, b.height);
}

bool eqStates(const SemanticStates& a, const SemanticStates& b) noexcept {
    return a.enabled == b.enabled && a.focusable == b.focusable && a.focused == b.focused &&
           a.checked == b.checked && a.selected == b.selected && a.expanded == b.expanded &&
           a.pressed == b.pressed;
}

A11yUpdate makeUpdate(A11yUpdateKind kind, const A11yNode& snap) {
    return A11yUpdate{kind, snap.semanticId, snap.role, snap.name,
                      snap.value, snap.states, snap.bounds, snap.clippedBounds, true};
}

A11yUpdate removedBeforeRename(const A11yNode& prev, const A11yNode& cur) {
    auto removed = makeUpdate(A11yUpdateKind::Removed, prev);
    if (cur.text && cur.text->password) removed.value.clear();
    if (cur.sensitive) {
        removed.name.clear();
        removed.value.clear();
    }
    return removed;
}

void diffExistingNode(const A11yNode& prev,
                      const A11yNode& cur,
                      std::vector<A11yUpdate>& out) {
    if (cur.name != prev.name) out.push_back(makeUpdate(A11yUpdateKind::NameChanged, cur));
    if (cur.value != prev.value) out.push_back(makeUpdate(A11yUpdateKind::ValueChanged, cur));
    const bool visibleChanged = cur.clippedBounds.empty() != prev.clippedBounds.empty();
    if (!eqStates(cur.states, prev.states) || visibleChanged)
        out.push_back(makeUpdate(A11yUpdateKind::StateChanged, cur));
    if (!eqRect(cur.bounds, prev.bounds) || !eqRect(cur.clippedBounds, prev.clippedBounds))
        out.push_back(makeUpdate(A11yUpdateKind::BoundsChanged, cur));
}

void populateRichText(const RichText& rich, A11yNode& n, bool sensitive) {
    A11yTextInfo info = n.text.value_or(A11yTextInfo{});
    info.readOnly = true;
    info.multiline = rich.lineCount() > 1;
    info.ranges.clear();
    if (sensitive) {
        n.name.clear();
        n.description.clear();
        n.value.clear();
        info.multiline = false;
        info.lengthBytes = 0;
        info.caretByte = info.anchorByte = 0;
        n.text = std::move(info);
        return;
    }
    n.actions |= actionBit(SemanticAction::SetTextSelection);
    n.value.clear();
    for (const auto& span : rich.spans()) {
        const std::size_t start = n.value.size();
        n.value.append(span.text);
        const std::size_t end = n.value.size();
        if (end == start) continue;
        info.ranges.push_back(A11yTextRange{
            start, end, span.bold, span.italic, span.underline, span.code,
            static_cast<bool>(span.onClick)});
    }
    info.lengthBytes = n.value.size();
    info.caretByte = std::min(info.caretByte, info.lengthBytes);
    info.anchorByte = std::min(info.anchorByte, info.lengthBytes);
    n.text = std::move(info);
}

void snapshotWidget(const Widget& w, A11yNode& n, bool inheritedSensitive) {
    n.id = w.nodeId();
    n.semanticId = w.semanticId;
    n.role = w.role;
    n.name = w.accessibleName;
    n.description = w.semanticDescription();
    n.states = w.states;
    n.states.focusable = w.focusable();
    if (n.role == SemanticRole::Radio) n.states.selected = n.states.checked;
    n.states.enabled = w.interactive();
    n.actions = w.semanticActions();
    n.bounds = w.bounds;
    n.clippedBounds = w.clippedBounds;
    n.textTruncated = w.textTruncated;
    n.range = w.semanticRange();
    n.text = w.semanticTextInfo();
    const bool password = w.isPasswordProtected() || (n.text && n.text->password);
    if (password) {
        if (!n.text) n.text.emplace();
        n.text->password = true;
    } else {
        n.value = w.value;
    }
    n.sensitive = inheritedSensitive || password;
    if (const auto* rich = dynamic_cast<const RichText*>(&w)) {
        populateRichText(*rich, n, n.sensitive);
    }
}

std::uint32_t oneBasedPosition(std::size_t index) {
    return static_cast<std::uint32_t>(std::min<std::size_t>(index, UINT32_MAX - 1)) + 1;
}

A11yNode virtualRow(const Widget& owner, std::size_t index, std::size_t count, RectF bounds,
                    SemanticRole role, bool selected, bool inheritedSensitive) {
    if (index > UINT32_MAX) throw std::overflow_error("Virtual row ID exhausted");
    A11yNode n;
    n.id = makeVirtualNodeId(owner.virtualOwnerSlot(), static_cast<std::uint32_t>(index));
    n.role = role;
    n.bounds = bounds;
    n.clippedBounds = bounds.intersected(owner.clippedBounds);
    n.states = owner.states;
    n.states.focusable = owner.focusable();
    n.states.enabled = owner.interactive();
    n.states.selected = selected;
    n.states.focused &= selected;
    n.actions = actionBit(SemanticAction::Select);
    n.posInSet = oneBasedPosition(index);
    n.setSize = static_cast<std::uint32_t>(std::min<std::size_t>(count, UINT32_MAX));
    n.sensitive = inheritedSensitive;
    return n;
}

// SnapshotPool has reset every slot after its last reader released it.
// Refill that storage in preorder, including the saved child buffers.
struct NodeWriter {
    std::vector<A11yNode>& slots;
    std::size_t used{};

    A11yNode& next() {
        if (used == slots.size()) slots.emplace_back();
        return slots[used++];
    }

    std::size_t link(std::size_t parent) {
        if (parent != std::string::npos) {
            auto& node = slots[used - 1];
            node.parentId = slots[parent].id;
            slots[parent].children.push_back(node.id);
        }
        return used - 1;
    }

    std::size_t append(std::size_t parent, A11yNode&& node) {
        auto& slot = next();
        if (node.children.empty()) node.children = std::move(slot.children);
        slot = std::move(node);
        return link(parent);
    }

    void rollback(std::size_t first) {
        slots.resize(first);
        used = first;
    }
};

void collectList(const VirtualList& list, NodeWriter& out, std::size_t parent, bool inheritedSensitive) {
    auto [lo, hi] = list.visibleRange();
    for (auto i = lo; i < hi; ++i) {
        auto n = virtualRow(list, i, list.items().size(), list.itemBounds(i),
                            SemanticRole::ListItem, list.currentIndex() == i, inheritedSensitive);
        if (n.clippedBounds.empty()) continue;
        n.semanticId = list.itemId(i);
        n.name = list.items()[i].title;
        n.description = list.items()[i].subtitle;
        n.value = list.items()[i].key;
        n.rowKey = list.items()[i].key;
        out.append(parent, std::move(n));
    }
}

A11yNode makeTableCellNode(const TableView& table, const A11yNode& row,
                           std::uint32_t index, std::uint32_t col, bool observed) {
    A11yNode cell;
    cell.id = makeVirtualCellNodeId(table.virtualOwnerSlot(), index, col);
    cell.semanticId = row.semanticId + "/c" + std::to_string(col);
    cell.role = SemanticRole::TableCell;
    cell.bounds = table.cellBounds(index, col);
    cell.clippedBounds = cell.bounds.intersected(row.clippedBounds);
    cell.states = row.states;
    cell.states.focused = false;
    cell.actions = row.actions;
    cell.posInSet = oneBasedPosition(col);
    cell.setSize = static_cast<std::uint32_t>(std::min<std::size_t>(table.columns().size(), UINT32_MAX));
    cell.sensitive = row.sensitive;
    cell.rowKey = row.rowKey;
    if (!cell.sensitive) cell.name = table.columns()[col].title;
    cell.tableCell = A11yTableCellInfo{index, col, 1, 1, cell.name, false};
    if (!cell.sensitive && !cell.clippedBounds.empty())
        cell.value = table.semanticCellText(index, col, observed);
    return cell;
}

bool collectTableCells(const TableView& table, NodeWriter& out, std::size_t parent,
                       std::size_t row, bool observed) {
    if (row > 0xFFFFFu || table.virtualOwnerSlot() > 0x3FFFFFFFu) return true;
    const auto revision = table.modelRevision();
    auto [lo, hi] = table.visibleColumnRange();
    for (auto col = lo; col < hi && col <= 0xFFFu; ++col) {
        auto cell = makeTableCellNode(table, out.slots[parent], static_cast<std::uint32_t>(row),
                                      static_cast<std::uint32_t>(col), observed);
        if (table.modelRevision() != revision) return false;
        if (!cell.clippedBounds.empty()) out.append(parent, std::move(cell));
    }
    return true;
}

void collectTable(const TableView& table, NodeWriter& out, std::size_t parent, bool observed) {
    auto [lo, hi] = table.visibleRowRange();
    const auto body = table.bodyBounds();
    const auto revision = table.modelRevision();
    const auto first = out.used;
    auto& nodes = out.slots;
    for (auto i = lo; i < hi; ++i) {
        auto n = virtualRow(table, i, table.rowCount(), table.rowBounds(i),
                            SemanticRole::TableRow, table.isRowSelected(i), nodes[parent].sensitive);
        n.states.focused &= (table.selectedRow() == i);
        n.clippedBounds = n.clippedBounds.intersected(body);
        if (n.clippedBounds.empty()) continue;
        n.semanticId = nodes[parent].semanticId + "/" + std::to_string(i);
        n.name = "Row " + std::to_string(n.posInSet);
        if (!n.sensitive) n.rowKey = table.rowKey(i);
        const auto row = out.append(parent, std::move(n));
        if (revision != table.modelRevision() || !collectTableCells(table, out, row, i, observed)) {
            // A provider replaced the model. Discard the entire obsolete slice.
            out.rollback(first);
            nodes[parent].children.clear();
            return;
        }
    }
}

using Models = std::unordered_map<NodeId, detail::VirtualModel>;
using TreeRows = std::vector<detail::VirtualModel::TreeRow>;

// Number the full model in preorder. Collapsing a branch changes flat indices
// but must never transfer a hidden child's ID to a different visible row.
void indexTree(const std::vector<TreeView::Node>& children, bool visible,
               std::uint64_t& slot, TreeRows& rows) {
    if (children.size() > UINT32_MAX) throw std::overflow_error("Too many tree siblings");
    const auto count = static_cast<std::uint32_t>(children.size());
    std::uint32_t position{};
    for (const auto& child : children) {
        if (slot > UINT32_MAX) throw std::overflow_error("Tree row ID exhausted");
        if (visible) rows.push_back({static_cast<std::uint32_t>(slot), ++position, count});
        ++slot;
        if (!child.children.empty()) indexTree(child.children, visible && child.expanded, slot, rows);
    }
}

struct Collection {
    NodeWriter nodes;
    Models& previous;
    bool observed;
    Models models{};
    bool modelChanged{};
    bool hasRichText{};

    template<class View>
    detail::VirtualModel& model(const View& view) {
        auto entry = previous.extract(view.nodeId());
        if (!entry.empty() && entry.mapped().revision == view.modelRevision())
            return models.insert(std::move(entry)).position->second;
        modelChanged = true;
        auto& model = models[view.nodeId()];
        model.revision = view.modelRevision();
        if constexpr (std::is_same_v<View, TreeView>) {
            std::uint64_t slot{};
            model.rows.reserve(view.visibleRowCount());
            indexTree(view.roots(), true, slot, model.rows);
        }
        return model;
    }
};

void collectTree(const TreeView& tree, NodeWriter& out, std::size_t parent, const TreeRows& rows,
                 bool inheritedSensitive) {
    auto [lo, hi] = tree.visibleRange();
    if (lo == hi) return;
    // Preserve the ancestor chain even when the viewport starts inside a branch.
    std::vector<std::size_t> indices;
    for (auto i = tree.visibleRows()[lo].parentFlatIndex; i != TreeView::kNone;
         i = tree.visibleRows()[i].parentFlatIndex)
        indices.push_back(i);
    std::reverse(indices.begin(), indices.end());
    for (auto i = lo; i < hi; ++i) indices.push_back(i);

    std::vector<std::size_t> ancestors{parent};
    for (auto i : indices) {
        const auto& row = tree.visibleRows()[i];
        if (row.separator) continue;
        const auto& identity = rows[i];
        auto n = virtualRow(tree, identity.slot, identity.siblings, tree.rowBounds(i),
                            SemanticRole::TreeItem, tree.selectedId() == row.id, inheritedSensitive);
        n.posInSet = identity.position;
        n.semanticId = out.slots[parent].semanticId + "/" + row.id;
        n.name = row.label;
        n.description = row.detail;
        n.value = row.id;
        n.rowKey = row.id;
        n.level = oneBasedPosition(row.depth);
        n.states.expanded = row.expanded;
        if (row.hasChildren)
            n.actions |= actionBit(row.expanded ? SemanticAction::Collapse : SemanticAction::Expand);
        ancestors.resize(row.depth + 1);
        ancestors.push_back(out.append(ancestors.back(), std::move(n)));
    }
}

void collectRows(const Widget& w, Collection& out, std::size_t parent, bool inheritedSensitive) {
    if (w.clippedBounds.empty()) return;
    if (auto* list = dynamic_cast<const VirtualList*>(&w))
        collectList(*list, out.nodes, parent, inheritedSensitive);
    if (auto* table = dynamic_cast<const TableView*>(&w)) {
        out.model(*table);
        collectTable(*table, out.nodes, parent, out.observed);
    }
    if (auto* tree = dynamic_cast<const TreeView*>(&w))
        collectTree(*tree, out.nodes, parent, out.model(*tree).rows, inheritedSensitive);
}

void collectWidget(const Widget& w, Collection& out, std::size_t parent, std::size_t index,
                   bool parentSensitive) {
    if (!w.visible || w.isDevToolsOverlay) return;
    const bool inheritedSensitive = parentSensitive || w.sensitiveData;
    auto& node = out.nodes.next();
    snapshotWidget(w, node, inheritedSensitive);
    if (node.role == SemanticRole::RichText) out.hasRichText = true;
    if (node.semanticId.empty()) {
        if (parent != std::string::npos) node.semanticId = out.nodes.slots[parent].semanticId;
        node.semanticId += "/@";
        node.semanticId += std::to_string(index);
    }
    const auto here = out.nodes.link(parent);
    node.children.reserve(std::min<std::size_t>(w.children().size(), 8192));
    // snapshotWidget also recognizes password semantics. Capture the flag
    // before appending rows can reallocate the vector.
    const bool subtreeSensitive = node.sensitive;
    collectRows(w, out, here, subtreeSensitive);
    std::size_t childIndex = 0;
    for (const auto& child : w.children())
        collectWidget(*child, out, here, childIndex++, subtreeSensitive);
}

// Mixed frames may include unpainted children and custom widgets whose public
// values changed independently of the reused leaves. Verify them in preorder.
bool sameMixedState(const Widget& w, const A11yNode& node) {
    auto states = w.states;
    states.focusable = w.focusable();
    states.enabled = w.interactive();
    if (w.role == SemanticRole::Radio) states.selected = states.checked;
    return eqStates(states, node.states) && w.textTruncated == node.textTruncated &&
           eqRect(w.bounds, node.bounds) && eqRect(w.clippedBounds, node.clippedBounds);
}

bool sameMixedMetadata(const Widget& w, const A11yNode& node) {
    if (node.sensitive || w.sensitiveData || w.isPasswordProtected()) return false;
    return w.accessibleName == node.name && w.value == node.value &&
           w.semanticDescription() == node.description && w.semanticActions() == node.actions &&
           w.semanticRange() == node.range && w.semanticTextInfo() == node.text;
}

bool sameMixedIdentity(const Widget& w, const A11yNode& node, const A11yNode* parent,
                       std::size_t index) {
    if (w.nodeId() != node.id || w.role != node.role) return false;
    if (node.parentId != (parent ? parent->id : kInvalidNodeId)) return false;
    if (!w.semanticId.empty()) return w.semanticId == node.semanticId;
    std::string_view path = node.semanticId;
    if (parent) {
        if (!path.starts_with(parent->semanticId)) return false;
        path.remove_prefix(parent->semanticId.size());
    }
    return path.starts_with("/@") && path.substr(2) == std::to_string(index);
}

bool requiresCollection(const Widget& w) {
    return dynamic_cast<const RichText*>(&w) || dynamic_cast<const VirtualList*>(&w) ||
           dynamic_cast<const TableView*>(&w) || dynamic_cast<const TreeView*>(&w);
}

struct MixedCheck {
    const SemanticSnapshot& previous;
    std::size_t next{};

    bool matches(const Widget& w, const A11yNode* parent, std::size_t index) {
        if (!w.visible || w.isDevToolsOverlay) return true;
        if (next >= previous.nodes.size() || requiresCollection(w)) return false;
        const auto& node = previous.nodes[next++];
        if (!sameMixedIdentity(w, node, parent, index) || !sameMixedState(w, node) ||
            !sameMixedMetadata(w, node)) return false;
        std::size_t childIndex = 0;
        for (const auto& child : w.children())
            if (!matches(*child, &node, childIndex++)) return false;
        return true;
    }
};

bool sameIdentityMetadata(const A11yNode& a, const A11yNode& b) {
    return a.semanticId == b.semanticId && a.role == b.role && a.name == b.name &&
           a.description == b.description && a.value == b.value;
}

bool samePresentationMetadata(const A11yNode& a, const A11yNode& b) {
    return eqStates(a.states, b.states) && a.actions == b.actions && a.range == b.range &&
           a.text == b.text;
}

bool sameRowMetadata(const A11yNode& a, const A11yNode& b) {
    return a.rowKey == b.rowKey && a.textTruncated == b.textTruncated &&
           a.sensitive == b.sensitive && a.tableCell == b.tableCell;
}

bool sameMetadata(const A11yNode& a, const A11yNode& b) {
    return sameIdentityMetadata(a, b) && samePresentationMetadata(a, b) && sameRowMetadata(a, b);
}

bool sameNode(const A11yNode& a, const A11yNode& b) {
    return a.parentId == b.parentId && a.children == b.children && a.level == b.level &&
           a.posInSet == b.posInSet && a.setSize == b.setSize && eqRect(a.bounds, b.bounds) &&
           eqRect(a.clippedBounds, b.clippedBounds) && sameMetadata(a, b);
}

using Batch = detail::QueuedA11yBatch;

struct NodeIndex {
    const SemanticSnapshot& snapshot;
    std::unordered_map<NodeId, std::size_t> indices;

    explicit NodeIndex(const SemanticSnapshot& source) : snapshot(source) {
        indices.reserve(source.nodes.size());
        for (std::size_t i = 0; i < source.nodes.size(); ++i) indices.emplace(source.nodes[i].id, i);
    }

    const A11yNode* find(NodeId id) const {
        auto it = indices.find(id);
        return it == indices.end() ? nullptr : &snapshot.nodes[it->second];
    }
};

// Legacy observers key by semanticId. Retire every old binding before reusing a path.
void emitRemovals(const SemanticSnapshot& prev, const NodeIndex& next,
                  std::vector<const A11yNode*>& matches, Batch& batch, bool legacy) {
    for (const auto& n : prev.nodes) {
        auto it = next.indices.find(n.id);
        if (it == next.indices.end()) {
            batch.delta.removed.push_back(n.id);
            if (legacy) batch.diffUpdates.push_back(makeUpdate(A11yUpdateKind::Removed, n));
            continue;
        }
        const auto& cur = next.snapshot.nodes[it->second];
        if (legacy && (cur.role != n.role || cur.semanticId != n.semanticId))
            batch.diffUpdates.push_back(removedBeforeRename(n, cur));
        else
            matches[it->second] = &n;
    }
}

// RichText has no editable selection of its own. Retain its accessibility
// selection only while the same document is exposed by the same widget.
void preserveDocumentSelection(const A11yNode* old, A11yNode& n) {
    if (n.role != SemanticRole::RichText || !old || !old->text || !n.text || n.sensitive) return;
    if (old->semanticId != n.semanticId || old->value != n.value || old->sensitive) return;
    n.text->anchorByte = old->text->anchorByte;
    n.text->caretByte = old->text->caretByte;
}

bool diffStableOrder(const SemanticSnapshot& prev, SemanticSnapshot& next, Batch& batch) {
    if (!std::equal(prev.nodes.begin(), prev.nodes.end(), next.nodes.begin(), next.nodes.end(),
                    [](const A11yNode& a, const A11yNode& b) { return a.id == b.id; })) return false;
    for (std::size_t i = 0; i < next.nodes.size(); ++i) {
        auto& node = next.nodes[i];
        preserveDocumentSelection(&prev.nodes[i], node);
        if (!sameNode(prev.nodes[i], node)) batch.delta.upserts.push_back(node);
    }
    return true;
}

void diffNodes(const SemanticSnapshot& prev, SemanticSnapshot& next,
               Batch& batch, bool legacy) {
    // Legacy observers must retire old bindings before a path or role can be reused.
    if (!legacy && diffStableOrder(prev, next, batch)) return;
    std::vector<const A11yNode*> matches(next.nodes.size());
    emitRemovals(prev, NodeIndex(next), matches, batch, legacy);
    for (std::size_t i = 0; i < next.nodes.size(); ++i) {
        auto& n = next.nodes[i];
        const auto* old = matches[i];
        preserveDocumentSelection(old, n);
        if (old && sameNode(*old, n)) continue;
        batch.delta.upserts.push_back(n);
        if (!legacy) continue;
        if (old) diffExistingNode(*old, n, batch.diffUpdates);
        else batch.diffUpdates.push_back(makeUpdate(A11yUpdateKind::Created, n));
    }
}

void appendFocus(const SemanticSnapshot& snapshot, std::vector<A11yUpdate>& out) {
    if (const auto* n = snapshot.find(snapshot.focusedId))
        out.push_back(makeUpdate(A11yUpdateKind::FocusChanged, *n));
    else
        out.push_back(A11yUpdate{A11yUpdateKind::FocusChanged, {}, SemanticRole::Window,
                                 {}, {}, {}, {}, {}, true});
}

void appendAnnouncements(const SemanticDelta& delta, std::vector<A11yUpdate>& out) {
    for (const auto& a : delta.announcements)
        out.push_back(A11yUpdate{A11yUpdateKind::Announcement, {}, SemanticRole::Alert,
                                 a.title, a.detail, {}, {}, {}, a.polite});
}

void buildLegacyInitial(Batch& batch) {
    for (const auto& n : batch.snapshot->nodes)
        batch.initUpdates.push_back(makeUpdate(A11yUpdateKind::Created, n));
    if (batch.snapshot->focusedId) appendFocus(*batch.snapshot, batch.initUpdates);
    appendAnnouncements(batch.delta, batch.initUpdates);
}

bool sameSnapshotContent(const SemanticSnapshot& a, const SemanticSnapshot& b) {
    const auto equal = [](const A11yNode& left, const A11yNode& right) {
        return left.id == right.id && sameNode(left, right);
    };
    return a.focusedId == b.focusedId &&
           std::equal(a.nodes.begin(), a.nodes.end(), b.nodes.begin(), b.nodes.end(), equal);
}

bool updateDelta(const SemanticSnapshot& prev, SemanticSnapshot& next, Batch& batch,
                 const Collection& out, bool legacy) {
    const bool changed = out.modelChanged || next.layoutRevision != prev.layoutRevision ||
                         !batch.delta.announcements.empty();
    // With no subscribers, only the snapshot revision is needed. RichText
    // still needs the full comparison to carry its accessible selection.
    if (!out.observed && !out.hasRichText) return changed || !sameSnapshotContent(prev, next);
    diffNodes(prev, next, batch, legacy);
    if (prev.focusedId != next.focusedId) {
        batch.delta.focusedId = next.focusedId;
        if (legacy) appendFocus(next, batch.diffUpdates);
        return true;
    }
    return changed || !batch.delta.upserts.empty() || !batch.delta.removed.empty();
}

std::shared_ptr<const SemanticSnapshot> advanceSnapshot(
    const UiContext& ctx, Widget& root, Batch& batch, bool legacy, Models& models, bool observed,
    const std::shared_ptr<detail::SnapshotPool>& pool) {
    auto prev = ctx.semanticSnapshot();
    auto next = acquire(pool);
    next->rootId = next->focusedId = kInvalidNodeId;
    next->windowGeneration = ctx.windowGeneration;
    next->layoutRevision = ctx.layoutRevision;
    if (prev) next->nodes.reserve(prev->nodes.size());
    Collection out{{next->nodes}, models, observed};
    collectWidget(root, out, std::string::npos, 0, false);
    next->nodes.resize(out.nodes.used);
    models = std::move(out.models);
    if (!next->nodes.empty()) next->rootId = next->nodes.front().id;
    if (auto* focus = ctx.focused(); focus && next->find(focus->nodeId()))
        next->focusedId = focus->nodeId();
    next->revision = batch.delta.baseRevision + 1;
    if (!prev || prev->windowGeneration != next->windowGeneration) return next;
    if (!updateDelta(*prev, *next, batch, out, legacy)) return prev;
    return next;
}

template<class Entries, class Observer>
void requestInit(Entries& entries, Observer* observer) {
    for (auto& entry : entries)
        if (!observer || entry.key == observer) entry.pendingInit = true;
}

template<class Entries>
void collectInit(Entries& entries, Batch& batch, bool reset) {
    for (auto& entry : entries) {
        if (entry.pendingInit || reset) batch.initTokens.push_back(entry.token);
        entry.pendingInit = false;
    }
}

Batch makeA11yBatch(std::uint64_t tokenLimit, std::uint64_t baseRevision,
                    std::vector<A11yAnnouncement>& announcements) {
    Batch batch;
    batch.tokenLimit = tokenLimit;
    batch.delta.baseRevision = baseRevision;
    batch.delta.announcements = std::exchange(announcements, {});
    return batch;
}

template<class A11yEntries, class SnapshotEntries>
void prepareObserverInits(A11yEntries& a11yEntries, SnapshotEntries& snapshotEntries,
                          Batch& batch, bool reset, bool legacy) {
    collectInit(a11yEntries, batch, reset);
    if (!batch.initTokens.empty()) buildLegacyInitial(batch);
    if (legacy) appendAnnouncements(batch.delta, batch.diffUpdates);
    collectInit(snapshotEntries, batch, reset);
}

void bindBatchToSnapshot(Batch& batch, const std::shared_ptr<const SemanticSnapshot>& snapshot) {
    batch.snapshot = snapshot;
    batch.delta.nextRevision = snapshot->revision;
}

bool shouldPublishBatch(const Batch& batch) {
    return !batch.initTokens.empty() || batch.delta.nextRevision != batch.delta.baseRevision;
}

template<class Entries, class Callback>
void deliver(const WeakRef<UiContext>& ctx, const Entries& entries, const Batch& batch, Callback send) {
    const auto recipients = entries;
    for (const auto& entry : recipients) {
        if (!ctx.alive()) return;
        if (entry.token >= batch.tokenLimit) continue;
        auto registered = std::find_if(entries.begin(), entries.end(),
                                       [&](const auto& e) { return e.token == entry.token; });
        if (registered == entries.end()) continue;
        const auto& tokens = batch.initTokens;
        bool init = std::find(tokens.begin(), tokens.end(), entry.token) != tokens.end();
        entry.ref.invoke([&](auto& observer) { send(observer, init); });
    }
}

template<class Entries>
void deliverSnapshots(const WeakRef<UiContext>& ctx, const Entries& entries, const Batch& batch) {
    deliver(ctx, entries, batch, [&](SemanticSnapshotObserver& obs, bool init) {
        if (init || batch.delta.baseRevision != batch.delta.nextRevision)
            obs.onSnapshot(batch.snapshot, init ? nullptr : &batch.delta);
    });
    if (!ctx.alive() || batch.initTokens.empty() || batch.delta.announcements.empty()) return;

    // The full snapshot already covers this revision. Recheck registrations after callbacks.
    SemanticDelta announcements;
    announcements.baseRevision = announcements.nextRevision = batch.snapshot->revision;
    announcements.announcements = batch.delta.announcements;
    deliver(ctx, entries, batch, [&](SemanticSnapshotObserver& obs, bool init) {
        if (init) obs.onSnapshot(batch.snapshot, &announcements);
    });
}

} // namespace

void BufferedA11yObserver::onUpdates(const std::vector<A11yUpdate>& updates) {
    for (const auto& u : updates) {
        if (queue_.size() >= capacity_) {
            queue_.pop_front();
            overflowed_ = true;
        }
        queue_.push_back(u);
    }
}

std::vector<A11yUpdate> BufferedA11yObserver::drain() {
    std::vector<A11yUpdate> out;
    out.reserve(queue_.size());
    for (auto& item : queue_) out.push_back(std::move(item));
    queue_.clear();
    return out;
}

bool BufferedA11yObserver::takeOverflowed() noexcept {
    return std::exchange(overflowed_, false);
}

void UiContext::pruneA11yObservers() {
    auto dead = [](const auto& entry) { return !entry.ref.alive(); };
    std::erase_if(a11yObservers_, dead);
    std::erase_if(snapshotObservers_, dead);
    if (!primaryA11yObserver_.alive()) {
        primaryA11yKey_ = nullptr;
        primaryA11yObserver_ = {};
    }
}

AccessibilityObserver* UiContext::accessibilityObserver() const {
    AccessibilityObserver* ptr = nullptr;
    auto observe = [&](AccessibilityObserver& obs) { ptr = &obs; };
    if (primaryA11yObserver_.invoke(observe)) return ptr;
    for (const auto& entry : a11yObservers_)
        if (entry.ref.invoke(observe)) return ptr;
    return nullptr;
}

void UiContext::addAccessibilityObserver(AccessibilityObserver* observer) {
    if (!observer) return;
    pruneA11yObservers();
    for (const auto& entry : a11yObservers_)
        if (entry.key == observer) return;
    a11yObservers_.push_back({observer, WeakRef<AccessibilityObserver>(*observer),
                              nextA11yObserverToken_++});
}

void UiContext::removeAccessibilityObserver(AccessibilityObserver* observer) {
    std::erase_if(a11yObservers_, [&](const auto& e) { return e.key == observer; });
    if (primaryA11yKey_ == observer) {
        primaryA11yKey_ = nullptr;
        primaryA11yObserver_ = {};
    }
}

void UiContext::setAccessibilityObserver(AccessibilityObserver* observer) {
    pruneA11yObservers();
    if (primaryA11yKey_ == observer) return;
    if (primaryA11yKey_) removeAccessibilityObserver(primaryA11yKey_);
    if (!observer) return;
    addAccessibilityObserver(observer);
    primaryA11yKey_ = observer;
    primaryA11yObserver_ = WeakRef<AccessibilityObserver>(*observer);
}

void UiContext::requestA11yResync(AccessibilityObserver* observer) {
    requestInit(a11yObservers_, observer);
}

void UiContext::addSemanticSnapshotObserver(SemanticSnapshotObserver* observer) {
    if (!observer) return;
    pruneA11yObservers();
    for (const auto& entry : snapshotObservers_)
        if (entry.key == observer) return;
    snapshotObservers_.push_back({observer, WeakRef<SemanticSnapshotObserver>(*observer),
                                  nextA11yObserverToken_++});
}

void UiContext::removeSemanticSnapshotObserver(SemanticSnapshotObserver* observer) {
    std::erase_if(snapshotObservers_, [&](const auto& e) { return e.key == observer; });
}

void UiContext::requestSemanticResync(SemanticSnapshotObserver* observer) {
    requestInit(snapshotObservers_, observer);
}

void UiContext::announce(std::string_view title, std::string_view detail, bool polite) {
    if (a11yObservers_.empty() && snapshotObservers_.empty()) return;
    if (title.empty() && detail.empty()) return;
    announcements_.push_back({kInvalidNodeId, std::string(title), std::string(detail), polite});
}

void UiContext::deliverA11yBatch(const Batch& batch) {
    WeakRef<UiContext> ctx(*this);
    deliverSnapshots(ctx, snapshotObservers_, batch);
    if (!ctx.alive()) return;
    deliver(ctx, a11yObservers_, batch, [&](AccessibilityObserver& obs, bool init) {
        const auto& updates = init ? batch.initUpdates : batch.diffUpdates;
        if (!updates.empty()) obs.onUpdates(updates);
    });
}

void UiContext::dispatchA11yUpdates(Batch batch) {
    if (a11yObservers_.empty() && snapshotObservers_.empty()) return;
    pendingBatches_.push_back(std::move(batch));
    if (dispatchingA11y_) return;
    dispatchingA11y_ = true;
    struct DispatchGuard {
        WeakRef<UiContext> ctx;
        ~DispatchGuard() {
            ctx.invoke([](UiContext& c) { c.dispatchingA11y_ = false; });
        }
    } guard{WeakRef<UiContext>(*this)};
    while (guard.ctx.alive() && !pendingBatches_.empty()) {
        auto next = std::move(pendingBatches_.front());
        pendingBatches_.pop_front();
        deliverA11yBatch(next);
    }
}

bool UiContext::mixedSemanticsMatch(const Widget& root) const {
    const auto previous = snapshot_;
    if (!previous || previous->layoutRevision != layoutRevision) return false;
    const auto* focus = focused();
    if (previous->focusedId != (focus ? focus->nodeId() : kInvalidNodeId)) return false;
    MixedCheck check{*previous};
    return check.matches(root, nullptr, 0) && check.next == previous->nodes.size();
}

void UiContext::syncA11yTree(Widget& root, bool retained) {
    pruneA11yObservers();
    const bool reset = !snapshot_ || snapshot_->windowGeneration != windowGeneration;
    Batch batch = makeA11yBatch(nextA11yObserverToken_, snapshot_ ? snapshot_->revision : 0,
                                announcements_);
    const bool legacy = !a11yObservers_.empty();
    if (!retained || reset || !batch.delta.announcements.empty()) {
        ++semanticPasses;
        if (!snapshotPool_) snapshotPool_ = std::make_shared<detail::SnapshotPool>();
        snapshot_ = advanceSnapshot(*this, root, batch, legacy, virtualModels_,
                                    legacy || !snapshotObservers_.empty(), snapshotPool_);
    }
    bindBatchToSnapshot(batch, snapshot_);
    prepareObserverInits(a11yObservers_, snapshotObservers_, batch, reset, !a11yObservers_.empty());
    if (!shouldPublishBatch(batch)) return;
    dispatchA11yUpdates(std::move(batch));
}

namespace {

Widget* findNode(Widget& w, NodeId id) {
    if (w.isDevToolsOverlay || !w.visible || !w.states.enabled) return nullptr;
    if (w.nodeId() == id) return &w;
    for (const auto& child : w.children())
        if (auto* found = findNode(*child, id)) return found;
    return nullptr;
}

bool setValue(Widget& w, const SemanticActionRequest& request) {
    if (auto* edit = dynamic_cast<LineEdit*>(&w)) {
        if (edit->readOnly) return false;
        edit->setText(request.stringArg);
        return true;
    }
    auto range = w.semanticRange();
    const auto v = request.numberArg;
    if (!range || !std::isfinite(v) || v < range->min || v > range->max) return false;
    if (auto* slider = dynamic_cast<Slider*>(&w)) slider->setValue(static_cast<float>(v));
    else if (auto* spin = dynamic_cast<SpinBox*>(&w)) spin->setValue(v);
    else return false;
    return true;
}

bool sendActionKey(Widget& target, UiContext& ctx, SemanticAction action) {
    KeyEvent e;
    e.pressed = true;
    switch (action) {
    case SemanticAction::Click:
    case SemanticAction::Select: e.key = Key::Return; break;
    case SemanticAction::Toggle: e.key = Key::Space; break;
    case SemanticAction::Increment: e.key = Key::Up; break;
    case SemanticAction::Decrement: e.key = Key::Down; break;
    case SemanticAction::Expand: e.key = Key::Right; break;
    case SemanticAction::Collapse: e.key = Key::Left; break;
    default: return false;
    }
    return target.onKey(e, ctx);
}

bool performAction(Widget& w, UiContext& ctx, const SemanticActionRequest& request) {
    if (!(w.semanticActions() & actionBit(request.action))) return false;
    if (request.action == SemanticAction::Focus) {
        if (!w.focusable()) return false;
        ctx.focus(&w, FocusReason::Accessibility);
        return true;
    }
    if (request.action == SemanticAction::SetValue) return setValue(w, request);
    if (request.action == SemanticAction::SetTextSelection) {
        auto* edit = dynamic_cast<TextInputTarget*>(&w);
        return edit && edit->setTextInputSelection(request.selAnchor, request.selCaret);
    }
    return sendActionKey(w, ctx, request.action);
}

bool treeAction(TreeView& tree, const A11yNode& node, SemanticAction action, const Models& models) {
    auto model = models.find(tree.nodeId());
    if (model == models.end() || model->second.revision != tree.modelRevision()) return false;
    const auto& rows = model->second.rows;
    const auto slot = static_cast<std::uint32_t>(node.id);
    auto it = std::ranges::lower_bound(rows, slot, {}, &detail::VirtualModel::TreeRow::slot);
    if (it == rows.end() || it->slot != slot) return false;
    const auto& row = tree.visibleRows()[it - rows.begin()];
    if (row.id != node.value) return false;
    if (action == SemanticAction::Select) {
        tree.selectId(node.value);
        return true;
    }
    const bool expand = action == SemanticAction::Expand;
    if (!row.hasChildren || row.expanded == expand) return false;
    return tree.setExpanded(node.value, expand);
}

bool tableAction(TableView& table, std::size_t index, const Models& models) {
    auto model = models.find(table.nodeId());
    if (model == models.end() || model->second.revision != table.modelRevision()) return false;
    if (index >= table.rowCount()) return false;
    table.selectRow(index);
    return true;
}

bool tableCellAction(Widget& owner, const A11yNode& node, SemanticAction action,
                     const Models& models) {
    if (action != SemanticAction::Select || !node.tableCell) return false;
    auto* table = dynamic_cast<TableView*>(&owner);
    if (!table) return false;
    const auto row = node.tableCell->rowIndex;
    const auto col = node.tableCell->colIndex;
    if (makeVirtualCellNodeId(owner.virtualOwnerSlot(), row, col) != node.id) return false;
    return tableAction(*table, row, models);
}

bool rowAction(Widget& owner, const A11yNode& node, SemanticAction action, const Models& models) {
    if (node.tableCell) return tableCellAction(owner, node, action, models);
    auto index = static_cast<std::uint32_t>(node.id);
    if (makeVirtualNodeId(owner.virtualOwnerSlot(), index) != node.id) return false;
    if (auto* tree = dynamic_cast<TreeView*>(&owner)) return treeAction(*tree, node, action, models);
    if (action != SemanticAction::Select) return false;
    if (auto* table = dynamic_cast<TableView*>(&owner)) return tableAction(*table, index, models);
    auto* list = dynamic_cast<VirtualList*>(&owner);
    if (!list || index >= list->items().size() || list->itemId(index) != node.semanticId) return false;
    list->select(index);
    return true;
}

NodeId ownerId(const SemanticSnapshot& snapshot, const A11yNode& node) {
    auto id = node.parentId;
    if (!isVirtualNodeId(id)) return id;
    const NodeIndex index(snapshot);
    auto remaining = snapshot.nodes.size();
    while (isVirtualNodeId(id)) {
        if (!remaining--) return kInvalidNodeId;
        const auto* parent = index.find(id);
        if (!parent) return kInvalidNodeId;
        id = parent->parentId;
    }
    return id;
}

bool currentRequest(const SemanticSnapshot* snapshot, const SemanticActionRequest& request,
                    std::uint64_t generation, const Widget& root) {
    return snapshot && request.windowGeneration == generation &&
           snapshot->windowGeneration == generation && snapshot->revision == request.expectedRevision &&
           root.nodeId() == snapshot->rootId;
}

bool textBoundary(std::string_view text, std::size_t offset) {
    return offset == text.size() || (offset < text.size() && (text[offset] & 0xc0) != 0x80);
}

bool currentDocument(const Widget& widget, const A11yNode& node) {
    const auto* rich = dynamic_cast<const RichText*>(&widget);
    if (!rich || !node.text || node.sensitive) return false;
    for (auto* w = &widget; w; w = w->parent())
        if (w->sensitiveData) return false;
    std::string_view rest = node.value;
    for (const auto& span : rich->spans()) {
        if (!rest.starts_with(span.text)) return false;
        rest.remove_prefix(span.text.size());
    }
    return rest.empty();
}

bool selectDocument(const Widget& widget, const A11yNode& node, const SemanticActionRequest& r,
                    std::shared_ptr<const SemanticSnapshot>& snapshot, Batch& batch) {
    if (!currentDocument(widget, node) || !textBoundary(node.value, r.selAnchor) ||
        !textBoundary(node.value, r.selCaret)) return false;
    if (node.text->anchorByte == r.selAnchor && node.text->caretByte == r.selCaret) return true;
    auto next = std::make_shared<SemanticSnapshot>(*snapshot);
    auto& updated = next->nodes[&node - snapshot->nodes.data()];
    updated.text->anchorByte = r.selAnchor;
    updated.text->caretByte = r.selCaret;
    batch.delta.baseRevision = next->revision++;
    batch.delta.upserts.push_back(updated);
    bindBatchToSnapshot(batch, next);
    snapshot = std::move(next);
    return true;
}

bool selectRichText(const A11yNode& n, SemanticAction action) {
    return n.role == SemanticRole::RichText && action == SemanticAction::SetTextSelection;
}

Widget* actionTarget(Widget& root, const SemanticSnapshot& snapshot, const A11yNode& node) {
    auto* target = findNode(root, isVirtualNodeId(node.id) ? ownerId(snapshot, node) : node.id);
    if (!target || !target->interactive() || !target->within(*root.focusScope())) return nullptr;
    return target;
}

bool validTarget(const A11yNode* node, SemanticAction action) {
    auto bit = actionBit(action);
    return node && node->states.enabled && std::has_single_bit(bit) && (node->actions & bit);
}

} // namespace

bool UiContext::dispatchSemanticAction(Widget& root, const SemanticActionRequest& request) {
    auto snapshot = snapshot_;
    if (root.contextPtr() != this) return false;
    if (!currentRequest(snapshot.get(), request, windowGeneration, root)) return false;
    const auto* node = snapshot->find(request.targetId);
    if (!validTarget(node, request.action)) return false;
    auto* target = actionTarget(root, *snapshot, *node);
    if (!target) return false;
    if (isVirtualNodeId(node->id)) return rowAction(*target, *node, request.action, virtualModels_);
    if (!selectRichText(*node, request.action)) return performAction(*target, *this, request);
    Batch batch;
    batch.tokenLimit = nextA11yObserverToken_;
    const bool ok = selectDocument(*target, *node, request, snapshot_, batch);
    if (batch.snapshot) {
        prepareObserverInits(a11yObservers_, snapshotObservers_, batch, false, !a11yObservers_.empty());
        dispatchA11yUpdates(std::move(batch));
    }
    return ok;
}

} // namespace nuski::ui
