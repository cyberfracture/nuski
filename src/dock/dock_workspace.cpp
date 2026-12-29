// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dock/dock_workspace.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace nuski::dock {
namespace {

constexpr float kTabMinWidth = 64.f;
constexpr float kTabMaxWidth = 220.f;
constexpr float kTabGap = 2.f;
constexpr float kTabPadX = 10.f;
constexpr float kCloseBtnSize = 16.f;
constexpr float kDragThresholdPx = 5.f;
constexpr float kEdgeZoneFraction = 0.25f;

class DockLeafHost final : public ui::Widget {
public:
    explicit DockLeafHost(std::uint64_t leafId)
        : Widget(ui::SemanticRole::Panel), leafId_(leafId) {
        semanticId = "dock/leaf/" + std::to_string(leafId);
    }

    std::uint64_t leafId() const noexcept { return leafId_; }

    gfx::SizeF measure(float availW, float availH) override {
        for (const auto& child : children()) {
            if (child->visible) return sized(child->measureCached(availW, availH));
        }
        return sized({});
    }

    void arrange(gfx::RectF box) override {
        setBounds(box);
        for (const auto& child : children()) {
            if (child->visible) child->arrange(box);
        }
    }

private:
    std::uint64_t leafId_;
};

bool containsPanel(const DockTabs& tabs, std::string_view id) noexcept {
    return std::find(tabs.panelIds.begin(), tabs.panelIds.end(), id) != tabs.panelIds.end();
}

const DockTabs* findTabsContaining(const DockNode* node, std::string_view id) noexcept {
    if (!node) return nullptr;
    if (const auto* tabs = node->asTabs()) {
        return containsPanel(*tabs, id) ? tabs : nullptr;
    }
    const auto* split = node->asSplit();
    if (const auto* left = findTabsContaining(split->first.get(), id)) return left;
    return findTabsContaining(split->second.get(), id);
}

DockTabs* findTabsContainingMut(DockNode* node, std::string_view id) {
    if (!node) return nullptr;
    if (auto* tabs = node->asTabs()) {
        return containsPanel(*tabs, id) ? tabs : nullptr;
    }
    auto* split = node->asSplit();
    if (auto* left = findTabsContainingMut(split->first.get(), id)) return left;
    return findTabsContainingMut(split->second.get(), id);
}

const DockTabs* findFirstTabs(const DockNode* node) {
    if (!node) return nullptr;
    if (const auto* tabs = node->asTabs()) return tabs;
    const auto* split = node->asSplit();
    if (const auto* left = findFirstTabs(split->first.get())) return left;
    return findFirstTabs(split->second.get());
}

DockTabs* findFirstTabsMut(DockNode* node) {
    if (!node) return nullptr;
    if (auto* tabs = node->asTabs()) return tabs;
    auto* split = node->asSplit();
    if (auto* left = findFirstTabsMut(split->first.get())) return left;
    return findFirstTabsMut(split->second.get());
}

DockSplit* findSplitByPath(DockNode* node, const std::vector<std::uint8_t>& path) {
    DockNode* cur = node;
    for (std::uint8_t step : path) {
        if (!cur) return nullptr;
        auto* split = cur->asSplit();
        if (!split) return nullptr;
        cur = step == 0 ? split->first.get() : split->second.get();
    }
    return cur ? cur->asSplit() : nullptr;
}

bool removePanelFromTabs(DockTabs& tabs, std::string_view panelId) {
    auto it = std::find(tabs.panelIds.begin(), tabs.panelIds.end(), panelId);
    if (it == tabs.panelIds.end()) return false;
    const auto idx = static_cast<std::size_t>(it - tabs.panelIds.begin());
    tabs.panelIds.erase(it);
    if (tabs.activePanelId == panelId) {
        tabs.activePanelId = tabs.panelIds.empty()
                                 ? std::string{}
                                 : tabs.panelIds[std::min(idx, tabs.panelIds.size() - 1)];
    }
    return true;
}

const DockTabs* removePanelFromTree(DockNode* node, std::string_view panelId) {
    if (!node) return nullptr;
    if (auto* tabs = node->asTabs()) return removePanelFromTabs(*tabs, panelId) ? tabs : nullptr;
    auto* split = node->asSplit();
    if (const auto* left = removePanelFromTree(split->first.get(), panelId)) return left;
    return removePanelFromTree(split->second.get(), panelId);
}

std::unique_ptr<DockNode> collapseNode(std::unique_ptr<DockNode> node) {
    if (!node) return nullptr;
    if (auto* tabs = node->asTabs()) {
        if (tabs->panelIds.empty()) return nullptr;
        if (!containsPanel(*tabs, tabs->activePanelId)) {
            tabs->activePanelId = tabs->panelIds.front();
        }
        return node;
    }
    auto* split = node->asSplit();
    split->first = collapseNode(std::move(split->first));
    split->second = collapseNode(std::move(split->second));
    if (!split->first) return std::move(split->second);
    if (!split->second) return std::move(split->first);
    return node;
}

bool isEdgeZone(DockZone zone) noexcept {
    return zone == DockZone::North || zone == DockZone::South ||
           zone == DockZone::East || zone == DockZone::West;
}

std::unique_ptr<DockNode> wrapWithSplit(std::unique_ptr<DockNode> existing,
                                        std::unique_ptr<DockNode> added,
                                        DockZone zone, std::uint16_t ratioQ16) {
    const bool isRow = (zone == DockZone::West || zone == DockZone::East);
    const ui::Direction axis = isRow ? ui::Direction::Row : ui::Direction::Column;
    const bool addedFirst = (zone == DockZone::West || zone == DockZone::North);
    if (addedFirst) {
        return DockNode::makeSplit(axis, ratioQ16, std::move(added), std::move(existing));
    }
    return DockNode::makeSplit(axis, ratioQ16, std::move(existing), std::move(added));
}

void insertIntoTabs(DockTabs& tabs, std::string_view newPanelId,
                    std::string_view targetPanelId, DockZone zone) {
    std::string id(newPanelId);
    if (zone == DockZone::TabBefore) {
        auto it = std::find(tabs.panelIds.begin(), tabs.panelIds.end(), targetPanelId);
        tabs.panelIds.insert(it, id);
    } else {
        tabs.panelIds.push_back(id);
    }
    tabs.activePanelId = std::move(id);
}

bool insertPanelAtTarget(std::unique_ptr<DockNode>& node, std::string_view newPanelId,
                         std::string_view targetPanelId, DockZone zone,
                         std::uint16_t ratioQ16) {
    if (!node) return false;
    if (auto* tabs = node->asTabs()) {
        if (!containsPanel(*tabs, targetPanelId)) return false;
        if (isEdgeZone(zone)) {
            auto added = DockNode::makeTabs(std::string(newPanelId), {std::string(newPanelId)});
            node = wrapWithSplit(std::move(node), std::move(added), zone, ratioQ16);
            return true;
        }
        insertIntoTabs(*tabs, newPanelId, targetPanelId, zone);
        return true;
    }
    auto* split = node->asSplit();
    return insertPanelAtTarget(split->first, newPanelId, targetPanelId, zone, ratioQ16) ||
           insertPanelAtTarget(split->second, newPanelId, targetPanelId, zone, ratioQ16);
}

bool insertPanelAtRoot(std::unique_ptr<DockNode>& root, std::string_view newPanelId,
                       DockZone zone, std::uint16_t ratioQ16) {
    std::string id(newPanelId);
    if (!root) {
        root = DockNode::makeTabs(id, {id});
        return true;
    }
    if (isEdgeZone(zone)) {
        auto added = DockNode::makeTabs(id, {id});
        root = wrapWithSplit(std::move(root), std::move(added), zone, ratioQ16);
        return true;
    }
    auto* firstTabs = findFirstTabsMut(root.get());
    if (!firstTabs) return false;
    if (zone == DockZone::TabBefore) {
        firstTabs->panelIds.insert(firstTabs->panelIds.begin(), id);
    } else {
        firstTabs->panelIds.push_back(id);
    }
    firstTabs->activePanelId = std::move(id);
    return true;
}

bool validRatioQ16(std::uint16_t ratioQ16) noexcept {
    return ratioQ16 >= kMinRatioQ16 && ratioQ16 <= kMaxRatioQ16;
}

template <class HasPanelFn>
bool validateTabsNode(const DockTabs& tabs, std::unordered_set<std::string>& seen,
                      const HasPanelFn& hasPanel) {
    if (tabs.panelIds.empty()) return false;
    for (const auto& id : tabs.panelIds) {
        if (id.empty() || !hasPanel(id)) return false;
        if (!seen.insert(id).second) return false;
    }
    return containsPanel(tabs, tabs.activePanelId);
}

template <class HasPanelFn>
bool validateNode(const DockNode* node, std::size_t depth,
                  std::unordered_set<std::string>& seen, const HasPanelFn& hasPanel) {
    if (!node || depth > kMaxDockDepth) return false;
    if (const auto* tabs = node->asTabs()) {
        return validateTabsNode(*tabs, seen, hasPanel);
    }
    const auto* split = node->asSplit();
    if (!split->first || !split->second || !validRatioQ16(split->ratioQ16)) return false;
    return validateNode(split->first.get(), depth + 1, seen, hasPanel) &&
           validateNode(split->second.get(), depth + 1, seen, hasPanel);
}

template <class HasPanelFn>
std::unique_ptr<DockNode> pruneUnknownPanels(std::unique_ptr<DockNode> node,
                                             const HasPanelFn& hasPanel) {
    if (!node) return nullptr;
    if (auto* tabs = node->asTabs()) {
        std::erase_if(tabs->panelIds, [&](const std::string& id) { return !hasPanel(id); });
        return collapseNode(std::move(node));
    }
    auto* split = node->asSplit();
    split->first = pruneUnknownPanels(std::move(split->first), hasPanel);
    split->second = pruneUnknownPanels(std::move(split->second), hasPanel);
    return collapseNode(std::move(node));
}

core::JsonValue serializeNode(const DockNode& node) {
    core::JsonValue::Object obj;
    if (const auto* tabs = node.asTabs()) {
        obj["type"] = "tabs";
        obj["activePanelId"] = tabs->activePanelId;
        core::JsonValue::Array ids;
        ids.reserve(tabs->panelIds.size());
        for (const auto& id : tabs->panelIds) ids.emplace_back(id);
        obj["panelIds"] = std::move(ids);
        return core::JsonValue(std::move(obj));
    }
    const auto* split = node.asSplit();
    obj["type"] = "split";
    obj["axis"] = split->axis == ui::Direction::Row ? "row" : "column";
    obj["ratioQ16"] = static_cast<std::int64_t>(split->ratioQ16);
    obj["first"] = serializeNode(*split->first);
    obj["second"] = serializeNode(*split->second);
    return core::JsonValue(std::move(obj));
}

const core::JsonValue* findField(const core::JsonValue::Object& obj, std::string_view key) {
    auto it = obj.find(std::string(key));
    return it == obj.end() ? nullptr : &it->second;
}

bool parseAxisField(const core::JsonValue::Object& obj, ui::Direction& axis) {
    const auto* val = findField(obj, "axis");
    const auto* str = val ? val->getIf<std::string>() : nullptr;
    if (!str) return false;
    if (*str == "row") {
        axis = ui::Direction::Row;
        return true;
    }
    if (*str == "column") {
        axis = ui::Direction::Column;
        return true;
    }
    return false;
}

bool parseRatioField(const core::JsonValue::Object& obj, std::uint16_t& ratioQ16) {
    const auto* val = findField(obj, "ratioQ16");
    const auto* raw = val ? val->getIf<std::int64_t>() : nullptr;
    if (!raw) return false;
    if (*raw < kMinRatioQ16 || *raw > kMaxRatioQ16) return false;
    ratioQ16 = static_cast<std::uint16_t>(*raw);
    return true;
}

bool parsePanelIdArray(const core::JsonValue::Array& arr,
                       std::unordered_set<std::string>& seen,
                       std::vector<std::string>& out) {
    if (arr.empty()) return false;
    out.reserve(arr.size());
    for (const auto& item : arr) {
        const auto* id = item.getIf<std::string>();
        if (!id || id->empty()) return false;
        if (!seen.insert(*id).second) return false;
        out.push_back(*id);
    }
    return true;
}

std::unique_ptr<DockNode> parseJsonNode(const core::JsonValue& val, std::size_t depth,
                                        std::unordered_set<std::string>& seen);

std::unique_ptr<DockNode> parseJsonTabs(const core::JsonValue::Object& obj,
                                        std::unordered_set<std::string>& seen) {
    const auto* idsVal = findField(obj, "panelIds");
    const auto* idsArr = idsVal ? idsVal->getIf<core::JsonValue::Array>() : nullptr;
    const auto* activeVal = findField(obj, "activePanelId");
    const auto* activeStr = activeVal ? activeVal->getIf<std::string>() : nullptr;
    if (!idsArr || !activeStr) return nullptr;
    std::vector<std::string> ids;
    if (!parsePanelIdArray(*idsArr, seen, ids)) return nullptr;
    auto node = DockNode::makeTabs(*activeStr, std::move(ids));
    if (!containsPanel(*node->asTabs(), *activeStr)) return nullptr;
    return node;
}

std::unique_ptr<DockNode> parseJsonSplit(const core::JsonValue::Object& obj, std::size_t depth,
                                         std::unordered_set<std::string>& seen) {
    ui::Direction axis{ui::Direction::Row};
    std::uint16_t ratioQ16{kDefaultRatioQ16};
    if (!parseAxisField(obj, axis) || !parseRatioField(obj, ratioQ16)) return nullptr;
    const auto* firstVal = findField(obj, "first");
    const auto* secondVal = findField(obj, "second");
    if (!firstVal || !secondVal) return nullptr;
    auto first = parseJsonNode(*firstVal, depth + 1, seen);
    auto second = parseJsonNode(*secondVal, depth + 1, seen);
    if (!first || !second) return nullptr;
    return DockNode::makeSplit(axis, ratioQ16, std::move(first), std::move(second));
}

std::unique_ptr<DockNode> parseJsonNode(const core::JsonValue& val, std::size_t depth,
                                        std::unordered_set<std::string>& seen) {
    if (depth > kMaxDockDepth) return nullptr;
    const auto* obj = val.getIf<core::JsonValue::Object>();
    if (!obj) return nullptr;
    const auto* typeVal = findField(*obj, "type");
    const auto* typeStr = typeVal ? typeVal->getIf<std::string>() : nullptr;
    if (!typeStr) return nullptr;
    if (*typeStr == "tabs") return parseJsonTabs(*obj, seen);
    if (*typeStr == "split") return parseJsonSplit(*obj, depth, seen);
    return nullptr;
}

struct SplitRects {
    gfx::RectF first;
    gfx::RectF handle;
    gfx::RectF second;
};

SplitRects computeSplitRects(gfx::RectF box, ui::Direction axis, std::uint16_t ratioQ16) {
    const float t = DockWorkspace::kSplitterThickness;
    const float ratio = q16ToRatio(ratioQ16);
    if (axis == ui::Direction::Row) {
        const float usable = std::max(0.f, box.width - t);
        const float firstW = std::floor(usable * ratio);
        const float handleW = std::min(t, std::max(0.f, box.width - firstW));
        gfx::RectF r1{box.x, box.y, firstW, box.height};
        gfx::RectF h{box.x + firstW, box.y, handleW, box.height};
        gfx::RectF r2{h.right(), box.y, std::max(0.f, box.right() - h.right()), box.height};
        return {r1, h, r2};
    }
    const float usable = std::max(0.f, box.height - t);
    const float firstH = std::floor(usable * ratio);
    const float handleH = std::min(t, std::max(0.f, box.height - firstH));
    gfx::RectF r1{box.x, box.y, box.width, firstH};
    gfx::RectF h{box.x, box.y + firstH, box.width, handleH};
    gfx::RectF r2{box.x, h.bottom(), box.width, std::max(0.f, box.bottom() - h.bottom())};
    return {r1, h, r2};
}

gfx::RectF previewRectForEdge(gfx::RectF leafBounds, DockZone zone) {
    const float hw = leafBounds.width * 0.5f;
    const float hh = leafBounds.height * 0.5f;
    switch (zone) {
    case DockZone::North:
        return {leafBounds.x, leafBounds.y, leafBounds.width, hh};
    case DockZone::South:
        return {leafBounds.x, leafBounds.y + hh, leafBounds.width, hh};
    case DockZone::West:
        return {leafBounds.x, leafBounds.y, hw, leafBounds.height};
    case DockZone::East:
        return {leafBounds.x + hw, leafBounds.y, hw, leafBounds.height};
    default:
        return leafBounds;
    }
}

DockZone classifyEdgeZone(float rx, float ry) {
    const float dWest = rx;
    const float dEast = 1.f - rx;
    const float dNorth = ry;
    const float dSouth = 1.f - ry;
    const float best = std::min(std::min(dWest, dEast), std::min(dNorth, dSouth));
    if (best >= kEdgeZoneFraction) return DockZone::Center;
    if (best == dNorth) return DockZone::North;
    if (best == dSouth) return DockZone::South;
    return best == dWest ? DockZone::West : DockZone::East;
}

std::optional<std::size_t> nextIndexForKey(window::Key key, std::size_t current,
                                           std::size_t count) {
    if (count == 0) return std::nullopt;
    switch (key) {
    case window::Key::Left:
    case window::Key::PageUp:
        return current > 0 ? current - 1 : count - 1;
    case window::Key::Right:
    case window::Key::PageDown:
        return (current + 1) % count;
    case window::Key::Home:
        return std::size_t{0};
    case window::Key::End:
        return count - 1;
    default:
        return std::nullopt;
    }
}

std::string findSurvivingPanel(const DockTabs& tabs, std::string_view excludedId) {
    for (const auto& id : tabs.panelIds) {
        if (id != excludedId) return id;
    }
    return {};
}

bool insertIntoCandidate(std::unique_ptr<DockNode>& candidate, std::string_view panelId,
                         std::string_view targetPanelId, DockZone zone,
                         std::uint16_t ratioQ16) {
    if (targetPanelId.empty()) {
        return insertPanelAtRoot(candidate, panelId, zone, ratioQ16);
    }
    return insertPanelAtTarget(candidate, panelId, targetPanelId, zone, ratioQ16);
}

bool extractJsonRoot(const core::JsonValue& json, const core::JsonValue*& outRoot) {
    const auto* obj = json.getIf<core::JsonValue::Object>();
    if (!obj) return false;
    const auto* verVal = findField(*obj, "version");
    const auto* ver = verVal ? verVal->getIf<std::int64_t>() : nullptr;
    if (!ver || *ver != static_cast<std::int64_t>(kLayoutSchemaVersion)) return false;
    outRoot = findField(*obj, "root");
    return outRoot != nullptr;
}

window::CursorShape resizeCursorForAxis(ui::Direction axis) noexcept {
    return axis == ui::Direction::Row ? window::CursorShape::ResizeEW
                                      : window::CursorShape::ResizeNS;
}

Color splitterGripColor(const ThemeTokens& t, bool dragging, bool hover) noexcept {
    if (dragging) return t.accent;
    return hover ? t.borderStrong : t.divider;
}

Color tabFillColor(const ThemeTokens& t, bool active, bool isHovered) noexcept {
    if (active) return t.surface;
    return isHovered ? t.surfaceHover : Color{0, 0, 0, 0};
}

gfx::RectF computeTabCloseRect(gfx::RectF tabRect, bool closable) noexcept {
    if (!closable || tabRect.width < kCloseBtnSize + 14.f || tabRect.height < kCloseBtnSize) return {};
    return {tabRect.right() - kCloseBtnSize - 4.f,
            tabRect.y + (tabRect.height - kCloseBtnSize) * 0.5f, kCloseBtnSize, kCloseBtnSize};
}

void collectPanelLeafMap(const DockNode* node,
                         std::unordered_map<std::string, std::uint64_t>& out) {
    if (!node) return;
    if (const auto* tabs = node->asTabs()) {
        for (const auto& id : tabs->panelIds) out[id] = tabs->leafId;
        return;
    }
    const auto* split = node->asSplit();
    collectPanelLeafMap(split->first.get(), out);
    collectPanelLeafMap(split->second.get(), out);
}

void clearMatching(std::string& slot, std::string_view id) noexcept {
    if (slot == id) slot.clear();
}

bool isPanelInteraction(bool isTabDrag, std::string_view dragPanelId,
                        bool isCloseDrag, std::string_view closePanelId,
                        std::string_view targetId) noexcept {
    return (isTabDrag && dragPanelId == targetId) ||
           (isCloseDrag && closePanelId == targetId);
}

} // namespace

std::uint16_t ratioToQ16(float ratio) noexcept {
    if (!std::isfinite(ratio)) return kDefaultRatioQ16;
    const float clamped = std::clamp(ratio, 0.1f, 0.9f);
    const long rounded = std::lround(static_cast<double>(clamped) * 65536.0);
    return static_cast<std::uint16_t>(
        std::clamp<long>(rounded, kMinRatioQ16, kMaxRatioQ16));
}

float q16ToRatio(std::uint16_t ratioQ16) noexcept {
    const auto clamped = std::clamp(ratioQ16, kMinRatioQ16, kMaxRatioQ16);
    return static_cast<float>(clamped) / 65536.f;
}

std::unique_ptr<DockNode> DockNode::makeSplit(ui::Direction axis, std::uint16_t ratioQ16,
                                              std::unique_ptr<DockNode> first,
                                              std::unique_ptr<DockNode> second) {
    auto node = std::make_unique<DockNode>();
    node->data = Split{axis, ratioQ16, std::move(first), std::move(second)};
    return node;
}

std::unique_ptr<DockNode> DockNode::makeTabs(std::string activePanelId,
                                             std::vector<std::string> panelIds,
                                             std::uint64_t leafId) {
    auto node = std::make_unique<DockNode>();
    node->data = Tabs{std::move(activePanelId), std::move(panelIds), leafId};
    return node;
}

std::unique_ptr<DockNode> DockNode::clone(const DockNode* node) {
    if (!node) return nullptr;
    if (const auto* tabs = node->asTabs()) {
        return makeTabs(tabs->activePanelId, tabs->panelIds, tabs->leafId);
    }
    const auto* split = node->asSplit();
    return makeSplit(split->axis, split->ratioQ16, clone(split->first.get()),
                     clone(split->second.get()));
}

DockWorkspace::DockWorkspace() : ui::Widget(ui::SemanticRole::Panel, "DockWorkspace") {
    states.focusable = true;
}

DockWorkspace::~DockWorkspace() = default;

bool DockWorkspace::registerPanel(std::string id, std::string title,
                                  std::unique_ptr<ui::Widget> widget, bool closable) {
    if (id.empty() || !widget || hasPanel(id)) return false;
    ui::Widget* raw = widget.get();
    raw->visible = false;
    PanelRecord rec{id, std::move(title), closable, raw, std::move(widget)};
    panels_.emplace(std::move(id), std::move(rec));
    return true;
}

bool DockWorkspace::addPanel(std::string id, std::string title,
                             std::unique_ptr<ui::Widget> widget,
                             std::string_view targetPanelId, DockZone zone, bool closable) {
    if (id.empty() || !widget || hasPanel(id)) return false;
    if (zone == DockZone::None) return false;
    auto candidate = DockNode::clone(root_.get());
    if (!insertIntoCandidate(candidate, id, targetPanelId, zone, kDefaultRatioQ16)) return false;
    std::unordered_set<std::string> seen;
    auto allowsPanel = [&](std::string_view p) { return p == id || hasPanel(p); };
    if (!validateNode(candidate.get(), 1, seen, allowsPanel)) return false;
    ui::Widget* raw = widget.get();
    PanelRecord rec{id, std::move(title), closable, raw, std::move(widget)};
    panels_.emplace(id, std::move(rec));
    return commitCandidate(std::move(candidate), id);
}

bool DockWorkspace::canSplitPanel(std::string_view targetId, std::string_view newPanelId,
                                  float ratio) const {
    if (targetId.empty() || newPanelId.empty() || targetId == newPanelId) return false;
    if (!hasPanel(newPanelId) || !std::isfinite(ratio)) return false;
    return findTabsContaining(root_.get(), targetId) != nullptr;
}

bool DockWorkspace::splitPanel(std::string_view targetId, std::string_view newPanelId,
                               ui::Direction axis, float ratio) {
    if (!canSplitPanel(targetId, newPanelId, ratio)) return false;
    auto candidate = DockNode::clone(root_.get());
    removePanelFromTree(candidate.get(), newPanelId);
    candidate = collapseNode(std::move(candidate));
    const DockZone zone = axis == ui::Direction::Row ? DockZone::East : DockZone::South;
    const std::uint16_t q16 = ratioToQ16(ratio);
    if (!insertPanelAtTarget(candidate, newPanelId, targetId, zone, q16)) return false;
    if (!validateCandidateTree(candidate.get())) return false;
    return commitCandidate(std::move(candidate), std::string(newPanelId));
}

void DockWorkspace::syncLeafVisibility(const DockTabs& tabs) {
    auto* host = findLeafHost(tabs.leafId);
    if (!host) return;
    for (const auto& pid : tabs.panelIds) {
        if (auto it = panels_.find(pid); it != panels_.end() && it->second.widget) {
            it->second.widget->visible = (pid == tabs.activePanelId);
        }
    }
    if (!host->bounds.empty()) host->arrange(host->bounds);
    for (auto& leaf : committedLeaves_) {
        if (leaf.leafId == tabs.leafId) leaf.activePanelId = tabs.activePanelId;
    }
}

bool DockWorkspace::setActivePanel(std::string_view id) {
    auto* tabs = findTabsContainingMut(root_.get(), id);
    if (!tabs) return false;
    const bool leafChanged = tabs->activePanelId != id;
    const bool activeChanged = activePanelId_ != id;
    activePanelId_ = std::string(id);
    tabs->activePanelId = activePanelId_;
    syncLeafVisibility(*tabs);
    if (leafChanged || activeChanged) activePanelChanged.emit(activePanelId_);
    return true;
}

std::unique_ptr<ui::Widget> DockWorkspace::detachPanel(const std::string& id) {
    auto candidate = DockNode::clone(root_.get());
    std::string successor;
    if (const auto* tabs = removePanelFromTree(candidate.get(), id); tabs && id == activePanelId_) {
        successor = tabs->activePanelId;
    }
    candidate = collapseNode(std::move(candidate));
    if (candidate && !validateCandidateTree(candidate.get())) return {};

    // Remove the registration before notifying observers of the new layout.
    auto entry = panels_.extract(id);
    if (entry.empty()) return {};
    auto& rec = entry.mapped();
    auto owned = rec.parked ? std::move(rec.parked) : rec.widget->parent()->take(*rec.widget);
    commitCandidate(std::move(candidate), std::move(successor));
    return owned;
}

bool DockWorkspace::closePanel(std::string_view id, bool force) {
    const std::string closedId(id);
    auto it = panels_.find(closedId);
    if (it == panels_.end()) return false;
    if (!force && !it->second.closable) return false;
    if (!detachPanel(closedId)) return false;
    panelClosed.emit(closedId);
    return true;
}

bool DockWorkspace::resolveMoveTarget(std::string_view panelId, std::string_view targetPanelId,
                                      DockZone zone, std::string& effectiveTarget) const {
    if (panelId.empty() || !hasPanel(panelId) || zone == DockZone::None) return false;
    if (panelId != targetPanelId) {
        effectiveTarget = std::string(targetPanelId);
        return effectiveTarget.empty() || findTabsContaining(root_.get(), effectiveTarget) != nullptr;
    }
    if (!isEdgeZone(zone)) return false;
    const auto* srcLeaf = findTabsContaining(root_.get(), panelId);
    if (!srcLeaf || srcLeaf->panelIds.size() <= 1) return false;
    effectiveTarget = findSurvivingPanel(*srcLeaf, panelId);
    return !effectiveTarget.empty();
}

bool DockWorkspace::movePanel(std::string_view panelId, std::string_view targetPanelId,
                              DockZone zone) {
    std::string effectiveTarget;
    if (!resolveMoveTarget(panelId, targetPanelId, zone, effectiveTarget)) return false;
    auto candidate = DockNode::clone(root_.get());
    removePanelFromTree(candidate.get(), panelId);
    candidate = collapseNode(std::move(candidate));
    if (!insertIntoCandidate(candidate, panelId, effectiveTarget, zone, kDefaultRatioQ16)) {
        return false;
    }
    if (!validateCandidateTree(candidate.get())) return false;
    return commitCandidate(std::move(candidate), std::string(panelId));
}

bool DockWorkspace::hasPanel(std::string_view id) const noexcept {
    return panels_.contains(id);
}

const ThemeTokens& DockWorkspace::chromeColors(const ui::UiContext& c) const noexcept {
    return chrome_.useCustomColors ? chrome_.colors : c.theme;
}

void DockWorkspace::setChromeStyle(DockChromeStyle style) {
    if (!style.useCustomColors) style.colors = {};
    if (!std::isfinite(style.tabRadius)) style.tabRadius = 4.f;
    if (!std::isfinite(style.tabFontSize)) style.tabFontSize = 13.f;
    style.tabRadius = std::clamp(style.tabRadius, 0.f, kTabStripHeight / 2);
    style.tabFontSize = std::clamp(style.tabFontSize, 1.f, kTabStripHeight);
    chrome_ = style;
    if (!bounds.empty()) arrange(bounds);
    else for (auto& leaf : committedLeaves_) layoutTabStrip(leaf);
    requestFrame();
}

bool DockWorkspace::setPanelTitle(std::string_view id, std::string_view title) {
    auto it = panels_.find(id);
    if (it == panels_.end()) return false;
    if (it->second.title == title) return true;
    it->second.title = title;
    for (auto& leaf : committedLeaves_) layoutTabStrip(leaf);
    requestFrame();
    return true;
}

bool DockWorkspace::setPanelTransparent(std::string_view id, bool transparent) {
    const auto it = panels_.find(id);
    if (it == panels_.end()) return false;
    if (std::exchange(it->second.transparent, transparent) != transparent) requestFrame();
    return true;
}

bool DockWorkspace::setPanelTabStripVisible(std::string_view id, bool showTabStrip) {
    const auto it = panels_.find(id);
    if (it == panels_.end()) return false;
    if (std::exchange(it->second.tabStripVisible, showTabStrip) == showTabStrip) return true;
    if (!bounds.empty()) arrange(bounds);
    if (!showTabStrip && tabBoundsForPanel(it->second.id).empty()) {
        const std::string_view panelId = it->second.id;
        clearMatching(hoveredTabId_, panelId);
        clearMatching(hoveredCloseId_, panelId);
        const bool tabDrag = dragMode_ == DragMode::TabPending ||
                             dragMode_ == DragMode::TabDragging;
        if (isPanelInteraction(tabDrag, dragPanelId_,
                               dragMode_ == DragMode::CloseButton,
                               pendingClosePanelId_, panelId)) {
            resetDragState();
        }
    }
    requestFrame();
    return true;
}

bool DockWorkspace::isPanelDocked(std::string_view id) const noexcept {
    return findTabsContaining(root_.get(), id) != nullptr;
}

ui::Widget* DockWorkspace::panelWidget(std::string_view id) const noexcept {
    auto it = panels_.find(id);
    return it == panels_.end() ? nullptr : it->second.widget;
}

std::optional<DockPanelInfo> DockWorkspace::panelInfo(std::string_view id) const {
    auto it = panels_.find(id);
    if (it == panels_.end()) return std::nullopt;
    const auto& r = it->second;
    return DockPanelInfo{r.id, r.title, r.closable, r.widget};
}

gfx::RectF DockWorkspace::leafBoundsForPanel(std::string_view id) const {
    for (const auto& leaf : committedLeaves_) {
        for (const auto& tab : leaf.tabs) {
            if (tab.panelId == id) return leaf.bounds;
        }
    }
    return {};
}

gfx::RectF DockWorkspace::tabBoundsForPanel(std::string_view id) const {
    for (const auto& leaf : committedLeaves_) {
        for (const auto& tab : leaf.tabs) {
            if (tab.panelId == id) return tab.tabRect;
        }
    }
    return {};
}

std::vector<gfx::RectF> DockWorkspace::splitterHandleBounds() const {
    std::vector<gfx::RectF> out;
    out.reserve(committedSplitters_.size());
    for (const auto& s : committedSplitters_) out.push_back(s.handleBounds);
    return out;
}

DockDropTarget DockWorkspace::hitTestDropZone(float x, float y,
                                              std::string_view draggedPanelId) const {
    if (!ui::contains(bounds, x, y)) {
        return DockDropTarget{DockZone::None, {}, 0, {}, {}, true};
    }
    const auto* leaf = findLeafAt(x, y);
    if (!leaf) return {};
    if (ui::contains(leaf->tabStripBounds, x, y)) {
        return hitTestTabStrip(*leaf, x, draggedPanelId);
    }
    return hitTestLeafBody(*leaf, x, y, draggedPanelId);
}

void DockWorkspace::setOnTearOff(TearOffCallback callback) {
    onTearOff_ = std::move(callback);
}

core::JsonValue DockWorkspace::saveLayoutJson() const {
    core::JsonValue::Object rootObj;
    rootObj["version"] = static_cast<std::int64_t>(kLayoutSchemaVersion);
    rootObj["root"] = root_ ? serializeNode(*root_) : core::JsonValue(nullptr);
    return core::JsonValue(std::move(rootObj));
}

std::string DockWorkspace::saveLayoutJsonString(unsigned indent) const {
    return saveLayoutJson().serialize(indent);
}

bool DockWorkspace::restoreLayoutJson(const core::JsonValue& json) {
    const core::JsonValue* rootVal = nullptr;
    if (!extractJsonRoot(json, rootVal)) return false;
    if (rootVal->type() == core::JsonValue::Type::Null) {
        return commitCandidate(nullptr);
    }
    std::unordered_set<std::string> seen;
    auto parsed = parseJsonNode(*rootVal, 1, seen);
    if (!parsed) return false;
    auto pruned = pruneUnknownPanels(std::move(parsed),
                                     [this](std::string_view id) { return hasPanel(id); });
    if (pruned && !validateCandidateTree(pruned.get())) return false;
    return commitCandidate(std::move(pruned));
}

bool DockWorkspace::restoreLayoutJson(std::string_view jsonText) {
    auto parsed = core::JsonValue::parse(jsonText);
    if (!parsed) return false;
    return restoreLayoutJson(*parsed);
}

void DockWorkspace::assignMissingLeafIds(DockNode* node) {
    if (!node) return;
    if (auto* tabs = node->asTabs()) {
        if (tabs->leafId == 0) tabs->leafId = nextLeafId();
        return;
    }
    auto* split = node->asSplit();
    assignMissingLeafIds(split->first.get());
    assignMissingLeafIds(split->second.get());
}

bool DockWorkspace::validateCandidateTree(const DockNode* node) const {
    std::unordered_set<std::string> seen;
    return validateNode(node, 1, seen, [this](std::string_view id) { return hasPanel(id); });
}

bool DockWorkspace::commitCandidate(std::unique_ptr<DockNode> candidate,
                                    std::string focusPanel) {
    assignMissingLeafIds(candidate.get());
    resetDragState();
    root_ = std::move(candidate);
    reconcileHosts();
    if (!bounds.empty()) arrange(bounds);
    syncActivePanelId(focusPanel);
    layoutChanged.emit();
    return true;
}

void DockWorkspace::collectLeafHostMap(
    const DockNode* node, std::unordered_map<std::uint64_t, const DockTabs*>& out) const {
    if (!node) return;
    if (const auto* tabs = node->asTabs()) {
        out[tabs->leafId] = tabs;
        return;
    }
    const auto* split = node->asSplit();
    collectLeafHostMap(split->first.get(), out);
    collectLeafHostMap(split->second.get(), out);
}

ui::Widget* DockWorkspace::findLeafHost(std::uint64_t leafId) const {
    auto it = leafHosts_.find(leafId);
    return it == leafHosts_.end() ? nullptr : it->second;
}

ui::Widget& DockWorkspace::ensureLeafHost(std::uint64_t leafId) {
    if (auto* existing = findLeafHost(leafId)) return *existing;
    auto& host = emplace<DockLeafHost>(leafId);
    leafHosts_[leafId] = &host;
    return host;
}

void DockWorkspace::parkUnplacedPanels(
    const std::unordered_map<std::string, std::uint64_t>& panelLeaf) {
    for (auto& [id, rec] : panels_) {
        if (panelLeaf.find(id) != panelLeaf.end()) continue;
        if (!rec.parked && rec.widget && rec.widget->parent()) {
            rec.parked = rec.widget->parent()->take(*rec.widget);
        }
        if (rec.widget) rec.widget->visible = false;
    }
}

void DockWorkspace::placeDockedPanels(const DockNode* node) {
    if (!node) return;
    if (const auto* tabs = node->asTabs()) {
        auto& host = ensureLeafHost(tabs->leafId);
        for (const auto& pid : tabs->panelIds) {
            auto& rec = panels_.at(pid);
            if (rec.widget->parent() != &host) {
                auto owned = rec.parked ? std::move(rec.parked)
                                        : rec.widget->parent()->take(*rec.widget);
                host.add(std::move(owned));
            }
            rec.widget->visible = (pid == tabs->activePanelId);
        }
        return;
    }
    const auto* split = node->asSplit();
    placeDockedPanels(split->first.get());
    placeDockedPanels(split->second.get());
}

void DockWorkspace::removeUnusedHosts(
    const std::unordered_map<std::uint64_t, const DockTabs*>& activeLeaves) {
    std::vector<std::uint64_t> stale;
    for (const auto& [leafId, host] : leafHosts_) {
        if (activeLeaves.find(leafId) == activeLeaves.end()) stale.push_back(leafId);
    }
    for (std::uint64_t leafId : stale) {
        auto* host = leafHosts_[leafId];
        leafHosts_.erase(leafId);
        if (host) take(*host);
    }
}

void DockWorkspace::reconcileHosts() {
    std::unordered_map<std::uint64_t, const DockTabs*> activeLeaves;
    collectLeafHostMap(root_.get(), activeLeaves);
    std::unordered_map<std::string, std::uint64_t> panelLeaf;
    collectPanelLeafMap(root_.get(), panelLeaf);
    parkUnplacedPanels(panelLeaf);
    placeDockedPanels(root_.get());
    removeUnusedHosts(activeLeaves);
}

void DockWorkspace::syncActivePanelId(std::string_view preferredPanel) {
    std::string next;
    if (!preferredPanel.empty() && isPanelDocked(preferredPanel)) {
        next = std::string(preferredPanel);
    } else if (const auto* leaf = findTabsContaining(root_.get(), activePanelId_)) {
        next = leaf->activePanelId;
    } else if (const auto* first = findFirstTabs(root_.get())) {
        next = first->activePanelId;
    }
    if (next == activePanelId_) return;
    activePanelId_ = std::move(next);
    activePanelChanged.emit(activePanelId_);
}

gfx::SizeF DockWorkspace::measure(float availW, float availH) {
    const float w = (availW > 0.f && std::isfinite(availW)) ? availW : 320.f;
    const float h = (availH > 0.f && std::isfinite(availH)) ? availH : 240.f;
    for (const auto& child : children()) {
        if (child->visible) child->measureCached(w, h);
    }
    return sized({w, h});
}

void DockWorkspace::arrange(gfx::RectF box) {
    setBounds(box);
    committedLeaves_.clear();
    committedSplitters_.clear();
    if (!root_) return;
    std::vector<std::uint8_t> path;
    arrangeNode(*root_, box, path);
}

void DockWorkspace::arrangeNode(const DockNode& node, gfx::RectF box,
                                std::vector<std::uint8_t>& path) {
    if (const auto* tabs = node.asTabs()) {
        arrangeLeaf(*tabs, box);
        return;
    }
    const auto* split = node.asSplit();
    const auto rects = computeSplitRects(box, split->axis, split->ratioQ16);
    committedSplitters_.push_back({path, split->axis, box, rects.handle, split->ratioQ16});
    path.push_back(0);
    arrangeNode(*split->first, rects.first, path);
    path.back() = 1;
    arrangeNode(*split->second, rects.second, path);
    path.pop_back();
}

bool DockWorkspace::leafShowsTabStrip(const DockTabs& tabs) const noexcept {
    if (!chrome_.showTabStrip) return false;
    if (tabs.panelIds.size() != 1) return true;
    const auto it = panels_.find(tabs.panelIds.front());
    return it == panels_.end() || it->second.tabStripVisible;
}

void DockWorkspace::arrangeLeaf(const DockTabs& tabs, gfx::RectF box) {
    const float stripH = leafShowsTabStrip(tabs) ? std::min(kTabStripHeight, std::max(0.f, box.height)) : 0.f;
    CommittedLeaf leaf;
    leaf.leafId = tabs.leafId;
    leaf.activePanelId = tabs.activePanelId;
    leaf.bounds = box;
    leaf.tabStripBounds = {box.x, box.y, box.width, stripH};
    leaf.contentBounds = {box.x, box.y + stripH, box.width, std::max(0.f, box.height - stripH)};
    leaf.tabs.reserve(tabs.panelIds.size());
    for (const auto& pid : tabs.panelIds) leaf.tabs.push_back({pid, {}, {}});
    if (stripH > 0.f) layoutTabStrip(leaf);
    if (auto* host = findLeafHost(tabs.leafId)) host->arrange(leaf.contentBounds);
    committedLeaves_.push_back(std::move(leaf));
}

std::string_view DockWorkspace::panelTitle(std::string_view id) const {
    const auto it = panels_.find(id);
    return it != panels_.end() ? std::string_view(it->second.title) : id;
}

void DockWorkspace::layoutTabStrip(CommittedLeaf& leaf) const {
    const std::size_t count = leaf.tabs.size();
    if (count == 0 || leaf.tabStripBounds.empty()) return;
    const float availW = std::max(0.f, leaf.tabStripBounds.width - 4.f);
    const float gap = std::min(kTabGap, availW / (2.f * static_cast<float>(count)));
    const float gaps = gap * static_cast<float>(count - 1);
    const float perTabMax = (availW - gaps) / static_cast<float>(count);
    float x = leaf.tabStripBounds.x + 2.f;
    const float y = leaf.tabStripBounds.y + 3.f;
    const float h = std::max(0.f, leaf.tabStripBounds.height - 4.f);
    for (auto& tab : leaf.tabs) {
        const auto it = panels_.find(tab.panelId);
        const bool closable = (it != panels_.end() && it->second.closable);
        const float closeExtra = closable ? 20.f : 0.f;
        const float idealW = textWidth(panelTitle(tab.panelId), chrome_.tabFontSize) + kTabPadX * 2.f + closeExtra;
        const float tabW = std::min(perTabMax, std::clamp(idealW, kTabMinWidth, kTabMaxWidth));
        tab.tabRect = {x, y, tabW, h};
        tab.closeRect = computeTabCloseRect(tab.tabRect, closable);
        x += tabW + gap;
    }
}

const DockWorkspace::CommittedSplitter* DockWorkspace::findSplitterAt(float x, float y) const {
    for (const auto& s : committedSplitters_) {
        if (ui::contains(s.handleBounds, x, y)) return &s;
    }
    return nullptr;
}

const DockWorkspace::CommittedLeaf* DockWorkspace::findLeafAt(float x, float y) const {
    for (const auto& leaf : committedLeaves_) {
        if (ui::contains(leaf.bounds, x, y)) return &leaf;
    }
    return nullptr;
}

const DockWorkspace::CommittedTab* DockWorkspace::findTabAt(const CommittedLeaf& leaf,
                                                            float x, float y) const {
    for (const auto& tab : leaf.tabs) {
        if (ui::contains(tab.tabRect, x, y)) return &tab;
    }
    return nullptr;
}

DockDropTarget DockWorkspace::hitTestTabStrip(const CommittedLeaf& leaf, float x,
                                              std::string_view draggedPanelId) const {
    if (!draggedPanelId.empty() && leaf.tabs.size() == 1 &&
        leaf.tabs.front().panelId == draggedPanelId) {
        return {DockZone::None, {}, 0, {}, leaf.bounds, false};
    }
    for (std::size_t i = 0; i < leaf.tabs.size(); ++i) {
        const auto& tab = leaf.tabs[i];
        if (x < tab.tabRect.x + tab.tabRect.width * 0.5f) {
            if (tab.panelId == draggedPanelId) return {DockZone::None, {}, i, {}, leaf.bounds, false};
            gfx::RectF bar{tab.tabRect.x - 1.5f, tab.tabRect.y + 2.f, 3.f,
                           std::max(4.f, tab.tabRect.height - 4.f)};
            return {DockZone::TabBefore, tab.panelId, i, bar, leaf.bounds, false};
        }
    }
    // Appending within a strip needs an anchor that survives removing the dragged tab.
    const auto& anchor = leaf.tabs.front().panelId == draggedPanelId
                             ? leaf.tabs.back().panelId : leaf.tabs.front().panelId;
    const auto& target = leaf.activePanelId == draggedPanelId ? anchor : leaf.activePanelId;
    return {DockZone::Center, target, leaf.tabs.size(), leaf.bounds, leaf.bounds, false};
}

DockDropTarget DockWorkspace::hitTestLeafBody(const CommittedLeaf& leaf, float x, float y,
                                              std::string_view draggedPanelId) const {
    if (!draggedPanelId.empty() && leaf.tabs.size() == 1 &&
        leaf.tabs.front().panelId == draggedPanelId) {
        return {DockZone::None, {}, 0, {}, leaf.bounds, false};
    }
    const gfx::RectF ref = leaf.contentBounds.empty() ? leaf.bounds : leaf.contentBounds;
    const float rx = std::clamp((x - ref.x) / std::max(1.f, ref.width), 0.f, 1.f);
    const float ry = std::clamp((y - ref.y) / std::max(1.f, ref.height), 0.f, 1.f);
    const DockZone zone = classifyEdgeZone(rx, ry);
    if (zone == DockZone::Center && !draggedPanelId.empty() &&
        findTabsContaining(root_.get(), draggedPanelId) ==
            findTabsContaining(root_.get(), leaf.activePanelId)) {
        return {DockZone::None, {}, 0, {}, leaf.bounds, false};
    }
    const gfx::RectF preview = previewRectForEdge(leaf.bounds, zone);
    return {zone, leaf.activePanelId, leaf.tabs.size(), preview, leaf.bounds, false};
}

ui::Widget* DockWorkspace::hitTest(float x, float y) {
    if (!visible || !ui::contains(clippedBounds, x, y)) return nullptr;
    if (dragMode_ == DragMode::Splitter || dragMode_ == DragMode::TabDragging) return this;
    if (findSplitterAt(x, y)) return this;
    if (const auto* leaf = findLeafAt(x, y); leaf && ui::contains(leaf->tabStripBounds, x, y)) {
        return this;
    }
    return ui::Widget::hitTest(x, y);
}

window::CursorShape DockWorkspace::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    if (dragMode_ == DragMode::TabDragging) return window::CursorShape::Grabbing;
    if (dragMode_ == DragMode::Splitter) return resizeCursorForAxis(dragSplitterAxis_);
    if (hasHoveredSplitter_) return resizeCursorForAxis(hoveredSplitterAxis_);
    if (!hoveredTabId_.empty() || !hoveredCloseId_.empty()) return window::CursorShape::Pointer;
    return window::CursorShape::Default;
}

bool DockWorkspace::transparentContent(const CommittedLeaf& leaf) const noexcept {
    const auto it = panels_.find(leaf.activePanelId);
    return it != panels_.end() && it->second.transparent;
}

void DockWorkspace::paint(gfx::Painter& p, ui::UiContext& c) {
    // Keep the single workspace fill for ordinary layouts, including an empty dock.
    const bool perLeaf = std::ranges::any_of(committedLeaves_, [this](const auto& leaf) {
        return transparentContent(leaf);
    });
    if (!perLeaf) c.fill(p, bounds, chromeColors(c).window);
    for (const auto& leaf : committedLeaves_) {
        const auto background = perLeaf && transparentContent(leaf) ? leaf.tabStripBounds : leaf.bounds;
        if (!background.empty()) {
            if (perLeaf) c.fill(p, background, chromeColors(c).window);
            c.fill(p, background, chromeColors(c).surface);
        }
        paintLeafChrome(p, c, leaf);
    }
    for (const auto& s : committedSplitters_) {
        if (perLeaf) c.fill(p, s.handleBounds, chromeColors(c).window);
        paintSplitter(p, c, s);
    }
}

void DockWorkspace::paintLeafChrome(gfx::Painter& p, ui::UiContext& c,
                                    const CommittedLeaf& leaf) const {
    const auto& t = chromeColors(c);
    if (chrome_.showTabStrip && !leaf.tabStripBounds.empty()) {
        c.fill(p, leaf.tabStripBounds, t.surfaceSunken);
        c.fill(p, {leaf.tabStripBounds.x, leaf.tabStripBounds.bottom() - 1.f,
                   leaf.tabStripBounds.width, 1.f}, t.divider);
        for (const auto& tab : leaf.tabs) {
            const bool active = (tab.panelId == leaf.activePanelId);
            const bool isHovered = (hovered && tab.panelId == hoveredTabId_);
            paintTab(p, c, tab, active, isHovered);
        }
    }
    if (chrome_.showLeafBorder) c.outline(p, leaf.bounds, t.border);
}

void DockWorkspace::paintTabCloseButton(gfx::Painter& p, ui::UiContext& c,
                                        const CommittedTab& tab) const {
    if (tab.closeRect.empty()) return;
    const auto& t = chromeColors(c);
    const bool closeHover = (hovered && tab.panelId == hoveredCloseId_);
    if (closeHover) c.fill(p, tab.closeRect, t.surfacePressed, 3.f);
    c.text(p, tab.closeRect, "x", closeHover ? t.danger : t.textMuted, 12.f, true, false);
}

void DockWorkspace::paintTab(gfx::Painter& p, ui::UiContext& c, const CommittedTab& tab,
                             bool active, bool isHovered) const {
    const auto& t = chromeColors(c);
    const Color bg = tabFillColor(t, active, isHovered);
    if (bg.a > 0) c.fill(p, tab.tabRect, bg, chrome_.tabRadius);
    if (active) {
        const float w = std::max(0.f, tab.tabRect.width - 8.f);
        c.fill(p, {tab.tabRect.x + 4.f, tab.tabRect.bottom() - 2.f, w, 2.f}, t.accent, 1.f);
    }
    const float rightInset = tab.closeRect.empty() ? kTabPadX : (kCloseBtnSize + 8.f);
    gfx::RectF textRect{tab.tabRect.x + kTabPadX, tab.tabRect.y,
                        std::max(0.f, tab.tabRect.width - kTabPadX - rightInset),
                        tab.tabRect.height};
    c.text(p, textRect, panelTitle(tab.panelId), active ? t.text : t.textSecondary, chrome_.tabFontSize, false,
           true);
    paintTabCloseButton(p, c, tab);
}

static void paintFlatDivider(gfx::Painter& p, ui::UiContext& c, ui::Direction axis,
                             gfx::RectF box, Color lineColor) {
    if (axis == ui::Direction::Row) {
        c.fill(p, {box.x + std::floor(box.width * 0.5f), box.y, 1.f, box.height}, lineColor);
    } else {
        c.fill(p, {box.x, box.y + std::floor(box.height * 0.5f), box.width, 1.f}, lineColor);
    }
}

void DockWorkspace::paintSplitter(gfx::Painter& p, ui::UiContext& c,
                                  const CommittedSplitter& s) const {
    const auto& t = chromeColors(c);
    const bool dragging = (dragMode_ == DragMode::Splitter && dragSplitterPath_ == s.path);
    const bool hover = (hovered && !dragging && hasHoveredSplitter_ &&
                        hoveredSplitterPath_ == s.path);
    const bool lit = dragging || hover;
    if (lit) c.fill(p, s.handleBounds, t.surfaceHover);
    if (!chrome_.showLeafBorder) {
        paintFlatDivider(p, c, s.axis, s.handleBounds, lit ? t.accent : t.divider);
        return;
    }
    const Color grip = splitterGripColor(t, dragging, hover);
    if (s.axis == ui::Direction::Row) {
        const float h = std::min(32.f, std::max(8.f, s.handleBounds.height * 0.3f));
        c.fill(p, {s.handleBounds.x + (s.handleBounds.width - 2.f) * 0.5f,
                   s.handleBounds.y + (s.handleBounds.height - h) * 0.5f, 2.f, h}, grip, 1.f);
        return;
    }
    const float w = std::min(32.f, std::max(8.f, s.handleBounds.width * 0.3f));
    c.fill(p, {s.handleBounds.x + (s.handleBounds.width - w) * 0.5f,
               s.handleBounds.y + (s.handleBounds.height - 2.f) * 0.5f, w, 2.f}, grip, 1.f);
}

void DockWorkspace::paintForeground(gfx::Painter& p, ui::UiContext& c) {
    if (dragMode_ != DragMode::TabDragging) return;
    const Color border = ensureContrast(chromeColors(c).accent, chromeColors(c).surface, 3.0);
    if (dropTarget_.valid()) {
        if (dropTarget_.zone == DockZone::TabBefore) {
            c.fill(p, dropTarget_.previewBounds, border, 1.5f);
            return;
        }
        const Color fill{border.r, border.g, border.b, 84};
        const gfx::RectF box = ui::inset(dropTarget_.previewBounds, 3.f, 3.f);
        c.fill(p, box, fill, 6.f);
        c.outline(p, box, border, 6.f, 2.f);
        return;
    }
    if (dropTarget_.outsideWorkspace && onTearOff_) {
        c.outline(p, ui::inset(bounds, 2.f, 2.f), border, 4.f, 2.f);
    }
}

bool DockWorkspace::beginSplitterDrag(const CommittedSplitter& splitter) {
    dragMode_ = DragMode::Splitter;
    dragSplitterPath_ = splitter.path;
    dragSplitterAxis_ = splitter.axis;
    dragSplitterParentBounds_ = splitter.parentBounds;
    states.pressed = true;
    return true;
}

bool DockWorkspace::beginTabPress(const CommittedTab& tab, float x, float y) {
    if (!tab.closeRect.empty() && ui::contains(tab.closeRect, x, y)) {
        dragMode_ = DragMode::CloseButton;
        pendingClosePanelId_ = tab.panelId;
        states.pressed = true;
        return true;
    }
    dragMode_ = DragMode::TabPending;
    dragPanelId_ = tab.panelId;
    dragStart_ = {x, y};
    dragPos_ = {x, y};
    dropTarget_ = {};
    states.pressed = true;
    return setActivePanel(dragPanelId_);
}

bool DockWorkspace::updateSplitterDrag(float x, float y) {
    auto* split = findSplitByPath(root_.get(), dragSplitterPath_);
    if (!split) return false;
    const bool isRow = (dragSplitterAxis_ == ui::Direction::Row);
    const float span = isRow ? dragSplitterParentBounds_.width : dragSplitterParentBounds_.height;
    const float usable = span - kSplitterThickness;
    if (usable <= 0.f) return true;
    const float coord = isRow ? (x - dragSplitterParentBounds_.x)
                              : (y - dragSplitterParentBounds_.y);
    const std::uint16_t nextQ16 = ratioToQ16((coord - kSplitterThickness * 0.5f) / usable);
    if (split->ratioQ16 == nextQ16) return true;
    split->ratioQ16 = nextQ16;
    if (!bounds.empty()) arrange(bounds);
    layoutChanged.emit();
    return true;
}

bool DockWorkspace::updateTabDrag(float x, float y) {
    dragPos_ = {x, y};
    if (dragMode_ == DragMode::TabPending) {
        const float dist = std::hypot(x - dragStart_.x, y - dragStart_.y);
        if (dist < kDragThresholdPx) return true;
        dragMode_ = DragMode::TabDragging;
    }
    dropTarget_ = hitTestDropZone(x, y, dragPanelId_);
    return true;
}

bool DockWorkspace::finishTabDrag(float x, float y) {
    std::string panelId = std::move(dragPanelId_);
    const auto finalTarget = hitTestDropZone(x, y, panelId);
    resetDragState();
    if (finalTarget.outsideWorkspace) {
        performTearOff(std::move(panelId));
        return true;
    }
    if (finalTarget.valid()) {
        movePanel(panelId, finalTarget.targetPanelId, finalTarget.zone);
    }
    return true;
}

bool DockWorkspace::finishCloseButton(float x, float y) {
    std::string closeId = std::move(pendingClosePanelId_);
    resetDragState();
    const auto* leaf = findLeafAt(x, y);
    const auto* tab = leaf ? findTabAt(*leaf, x, y) : nullptr;
    if (tab && tab->panelId == closeId && ui::contains(tab->closeRect, x, y)) {
        closePanel(closeId);
    }
    return true;
}

bool DockWorkspace::finishPointerDrag(float x, float y) {
    if (dragMode_ == DragMode::TabDragging) return finishTabDrag(x, y);
    if (dragMode_ == DragMode::CloseButton) return finishCloseButton(x, y);
    const bool wasActive = (dragMode_ != DragMode::None);
    resetDragState();
    return wasActive;
}

void DockWorkspace::clearHoverState() noexcept {
    hasHoveredSplitter_ = false;
    hoveredSplitterPath_.clear();
    hoveredTabId_.clear();
    hoveredCloseId_.clear();
}

void DockWorkspace::updateHoverState(float x, float y) {
    clearHoverState();
    if (const auto* s = findSplitterAt(x, y)) {
        hasHoveredSplitter_ = true;
        hoveredSplitterPath_ = s->path;
        hoveredSplitterAxis_ = s->axis;
        return;
    }
    const auto* leaf = findLeafAt(x, y);
    const auto* tab = leaf ? findTabAt(*leaf, x, y) : nullptr;
    if (!tab) return;
    hoveredTabId_ = tab->panelId;
    if (!tab->closeRect.empty() && ui::contains(tab->closeRect, x, y)) {
        hoveredCloseId_ = tab->panelId;
    }
}

void DockWorkspace::performTearOff(std::string panelId) {
    if (!onTearOff_) return;
    auto callback = onTearOff_;
    if (auto widget = detachPanel(panelId)) {
        callback(std::move(panelId), std::move(widget));
    }
}

bool DockWorkspace::handleTabPress(const CommittedTab& tab, const window::PointerButtonEvent& e) {
    if (e.button == window::MouseButton::Right) {
        tabContextMenuRequested.emit(tab.panelId, e.x, e.y);
        return true;
    }
    if (e.clickCount == 2 && !ui::contains(tab.closeRect, e.x, e.y)) {
        tabDoubleClicked.emit(tab.panelId);
        return true;
    }
    return beginTabPress(tab, e.x, e.y);
}

bool DockWorkspace::onPointer(const window::PointerButtonEvent& e, ui::UiContext&) {
    if (e.button == window::MouseButton::Left) {
        if (!e.pressed) return finishPointerDrag(e.x, e.y);
        if (const auto* s = findSplitterAt(e.x, e.y)) return beginSplitterDrag(*s);
    } else if (!e.pressed || e.button != window::MouseButton::Right) {
        return false;
    }
    const auto* leaf = findLeafAt(e.x, e.y);
    const auto* tab = leaf ? findTabAt(*leaf, e.x, e.y) : nullptr;
    return tab && handleTabPress(*tab, e);
}

bool DockWorkspace::onMove(const window::PointerMoveEvent& e, ui::UiContext&) {
    if (dragMode_ == DragMode::Splitter) return updateSplitterDrag(e.x, e.y);
    if (dragMode_ == DragMode::TabPending || dragMode_ == DragMode::TabDragging) {
        return updateTabDrag(e.x, e.y);
    }
    updateHoverState(e.x, e.y);
    return hasHoveredSplitter_ || !hoveredTabId_.empty();
}

void DockWorkspace::onCancel() {
    resetDragState();
    ui::Widget::onCancel();
}

void DockWorkspace::resetDragState() noexcept {
    clearHoverState();
    dragMode_ = DragMode::None;
    dragSplitterPath_.clear();
    dragPanelId_.clear();
    pendingClosePanelId_.clear();
    dropTarget_ = {};
    states.pressed = false;
}

const DockTabs* DockWorkspace::resolveKeyboardLeaf(const ui::UiContext& c) const {
    if (const auto* focused = c.focused(); focused && focused != this) {
        for (const auto& [id, rec] : panels_) {
            if (rec.widget && focused->within(*rec.widget)) {
                return findTabsContaining(root_.get(), id);
            }
        }
    }
    if (!activePanelId_.empty()) {
        if (const auto* leaf = findTabsContaining(root_.get(), activePanelId_)) return leaf;
    }
    return findFirstTabs(root_.get());
}

bool DockWorkspace::stepActiveLeafTab(const DockTabs& leaf, window::Key key) {
    const auto& ids = leaf.panelIds;
    if (ids.size() <= 1) return false;
    auto it = std::find(ids.begin(), ids.end(), leaf.activePanelId);
    const std::size_t current = it == ids.end() ? 0 : static_cast<std::size_t>(it - ids.begin());
    const auto target = nextIndexForKey(key, current, ids.size());
    if (!target) return false;
    return setActivePanel(ids[*target]);
}

bool DockWorkspace::onKey(const window::KeyEvent& e, ui::UiContext& c) {
    if (e.key == window::Key::Escape && dragMode_ != DragMode::None) {
        onCancel();
        return true;
    }
    const bool workspaceFocused = (c.focused() == this);
    const bool ctrlMod = (e.mods & window::ModCtrl) != 0;
    if (!workspaceFocused && !ctrlMod) return false;
    const auto* leaf = resolveKeyboardLeaf(c);
    if (!leaf || !stepActiveLeafTab(*leaf, e.key)) return false;
    if (!workspaceFocused) c.focus(this);
    return true;
}

} // namespace nuski::dock
