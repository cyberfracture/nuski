// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/devtools/inspector.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace nuski::devtools {
namespace {

constexpr float kHeaderHeight = 30.f;
constexpr float kRowHeight = 20.f;
constexpr float kDetailHeight = 108.f;
constexpr float kProfilerStripHeight = 76.f;

constexpr Color kHudBg{18, 22, 30, 236};
constexpr Color kHudHeaderBg{28, 34, 46, 245};
constexpr Color kHudBorder{72, 84, 108, 255};
constexpr Color kHudText{238, 242, 248, 255};
constexpr Color kHudMuted{166, 178, 198, 255};
constexpr Color kHudAccent{88, 166, 255, 255};
constexpr Color kSelectedFill{88, 166, 255, 42};
constexpr Color kHoveredFill{64, 212, 196, 36};
constexpr Color kHoveredStroke{64, 212, 196, 235};
constexpr Color kClipStroke{80, 200, 120, 235};
constexpr Color kDangerBg{196, 40, 52, 242};
constexpr Color kDangerStroke{244, 92, 104, 255};
constexpr Color kLayoutBar{88, 166, 255, 235};
constexpr Color kPaintBar{246, 184, 68, 235};
constexpr Color kPresentBar{82, 208, 134, 235};
constexpr Color kBudgetLine{244, 92, 104, 180};

std::string formatNumber(double value, int decimals) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
    return buf;
}

std::string formatNodeId(ui::NodeId id) {
    if (ui::isVirtualNodeId(id)) {
        const auto slot = static_cast<std::uint32_t>((id >> 32) & 0x7FFFFFFFu);
        const auto row = static_cast<std::uint32_t>(id & 0xFFFFFFFFu);
        return "v#" + std::to_string(slot) + ":" + std::to_string(row);
    }
    return "#" + std::to_string(id);
}

std::string formatRect(gfx::RectF r) {
    return formatNumber(r.x, 0) + "," + formatNumber(r.y, 0) + " " +
           formatNumber(r.width, 0) + "x" + formatNumber(r.height, 0);
}

std::string formatRatioBadge(const agent::AuditViolation& issue) {
    return "WCAG " + formatNumber(issue.actual, 2) + ":1 < " + formatNumber(issue.required, 1);
}

std::string joinTokens(std::span<const std::string_view> tokens) {
    if (tokens.empty()) return "none";
    std::string out;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (i > 0) out += ",";
        out.append(tokens[i]);
    }
    return out;
}

gfx::RectF clampBadgeBox(gfx::RectF bounds, gfx::RectF anchor, float w, float h) noexcept {
    const float x = std::clamp(anchor.x, bounds.x, std::max(bounds.x, bounds.right() - w));
    const float above = anchor.y - h - 2.f;
    const float y = above >= bounds.y ? above : std::min(anchor.y + 2.f, std::max(bounds.y, bounds.bottom() - h));
    return {x, y, w, h};
}

float treeListHeight(gfx::RectF panel) noexcept {
    if (panel.empty()) return 0.f;
    const float top = panel.y + kHeaderHeight + 4.f;
    return std::max(0.f, panel.bottom() - top - (kDetailHeight + 8.f));
}

} // namespace

// --- FrameProfiler ---

void FrameProfiler::push(const FrameSample& sample) noexcept {
    ring_[head_] = sample;
    head_ = (head_ + 1) % kCapacity;
    if (count_ < kCapacity) ++count_;
    ++totalRecorded_;
}

void FrameProfiler::clear() noexcept {
    head_ = 0;
    count_ = 0;
    totalRecorded_ = 0;
}

const FrameSample& FrameProfiler::at(std::size_t chronologicalIndex) const {
    if (chronologicalIndex >= count_) throw std::out_of_range("FrameProfiler index out of range");
    const std::size_t oldest = (count_ == kCapacity) ? head_ : 0;
    return ring_[(oldest + chronologicalIndex) % kCapacity];
}

const FrameSample& FrameProfiler::latest() const {
    if (count_ == 0) throw std::out_of_range("FrameProfiler is empty");
    return ring_[(head_ + kCapacity - 1) % kCapacity];
}

double FrameProfiler::percentile(std::span<const double> sortedValues, double p) noexcept {
    if (sortedValues.empty()) return 0.0;
    const double clamped = std::clamp(p, 0.0, 100.0);
    const double pos = (clamped / 100.0) * static_cast<double>(sortedValues.size() - 1);
    const auto lo = static_cast<std::size_t>(std::floor(pos));
    const auto hi = std::min(sortedValues.size() - 1, lo + 1);
    const double frac = pos - static_cast<double>(lo);
    return sortedValues[lo] + (sortedValues[hi] - sortedValues[lo]) * frac;
}

ProfilerSummary FrameProfiler::summarize() const {
    ProfilerSummary summary;
    summary.count = count_;
    if (count_ == 0) return summary;
    std::vector<double> totals;
    totals.reserve(count_);
    double sumLayout = 0.0, sumPaint = 0.0, sumPresent = 0.0;
    double sumPrims = 0.0, sumDirty = 0.0;
    for (std::size_t i = 0; i < count_; ++i) {
        const auto& s = at(i);
        totals.push_back(s.totalUs());
        sumLayout += s.layoutUs;
        sumPaint += s.paintUs;
        sumPresent += s.presentUs;
        sumPrims += static_cast<double>(s.primCount);
        sumDirty += static_cast<double>(s.dirtyTiles);
    }
    std::sort(totals.begin(), totals.end());
    const double inv = 1.0 / static_cast<double>(count_);
    summary.p50TotalUs = percentile(totals, 50.0);
    summary.p95TotalUs = percentile(totals, 95.0);
    summary.p99TotalUs = percentile(totals, 99.0);
    summary.maxTotalUs = totals.back();
    summary.avgLayoutUs = sumLayout * inv;
    summary.avgPaintUs = sumPaint * inv;
    summary.avgPresentUs = sumPresent * inv;
    summary.avgPrimCount = sumPrims * inv;
    summary.avgDirtyTiles = sumDirty * inv;
    summary.latestRetainedHits = latest().retainedHits;
    return summary;
}

// --- DevToolsInspector ---

DevToolsInspector::DevToolsInspector() : ui::Widget(ui::SemanticRole::Panel, "DevTools Inspector") {
    isDevToolsOverlay = true;
    semanticId = "devtools/inspector";
    states.focusable = false;
    visible = true;
}

bool DevToolsInspector::handleShortcut(const ui::KeyEvent& event) {
    if (!event.pressed || event.key != ui::Key::F12 || event.mods != window::ModNone) return false;
    toggle();
    return true;
}

void DevToolsInspector::bindShortcut(ui::UiContext& context) {
    WeakRef<DevToolsInspector> self(*this);
    context.shortcut(ui::Key::F12, window::ModNone, [self] {
        self.invoke([](DevToolsInspector& inspector) { inspector.toggle(); });
    });
}

void DevToolsInspector::setOpen(bool open) noexcept {
    open_ = open;
    if (!open_) hoveredNodeId_ = ui::kInvalidNodeId;
}

void DevToolsInspector::setSnapshot(std::shared_ptr<const ui::SemanticSnapshot> snapshot) {
    snapshot_ = std::move(snapshot);
    rebuildTreeEntries();
}

void DevToolsInspector::updateFrame(const gfx::DrawList& frame,
                                    std::shared_ptr<const ui::SemanticSnapshot> snapshot,
                                    std::span<const std::uint8_t> rgbaPixels,
                                    unsigned width,
                                    unsigned height,
                                    const ui::UiContext* context) {
    setSnapshot(std::move(snapshot));
    const ui::SemanticSnapshot empty{};
    lastAudit_ = agent::auditPassive(frame, snapshot_ ? *snapshot_ : empty,
                                     rgbaPixels, width, height, context);
}

void DevToolsInspector::rebuildTreeEntries() {
    treeEntries_.clear();
    if (!snapshot_) return;
    std::unordered_map<ui::NodeId, std::uint32_t> depthById;
    depthById.reserve(snapshot_->nodes.size());
    treeEntries_.reserve(snapshot_->nodes.size());
    for (const auto& node : snapshot_->nodes) {
        std::uint32_t depth = 0;
        if (auto it = depthById.find(node.parentId); it != depthById.end()) depth = it->second + 1;
        depthById.emplace(node.id, depth);
        treeEntries_.push_back({&node, depth});
    }
    const float listH = treeListHeight(panelRect());
    const float viewportH = listH > 0.f ? listH : 120.f;
    const float maxScroll = std::max(0.f, float(treeEntries_.size()) * kRowHeight - viewportH);
    treeScrollY_ = std::clamp(treeScrollY_, 0.f, maxScroll);
}

ui::NodeId DevToolsInspector::hitTestSnapshot(float x, float y) const noexcept {
    if (!snapshot_) return ui::kInvalidNodeId;
    for (auto it = snapshot_->nodes.rbegin(); it != snapshot_->nodes.rend(); ++it) {
        if (ui::contains(it->clippedBounds, x, y)) return it->id;
    }
    return ui::kInvalidNodeId;
}

gfx::RectF DevToolsInspector::panelRect() const noexcept {
    if (bounds.empty()) return {};
    const float w = std::min(340.f, std::max(220.f, bounds.width * 0.36f));
    const float clampedW = std::min(w, bounds.width);
    return {bounds.right() - clampedW, bounds.y, clampedW, bounds.height};
}

gfx::RectF DevToolsInspector::profilerStripRect() const noexcept {
    const auto panel = panelRect();
    const float availW = std::max(0.f, panel.x - bounds.x);
    if (availW < 180.f || bounds.height < kProfilerStripHeight + 24.f) return {};
    const float w = std::min(availW - 16.f, 440.f);
    return {bounds.x + 8.f, bounds.bottom() - kProfilerStripHeight - 8.f, w, kProfilerStripHeight};
}

gfx::RectF DevToolsInspector::panelListRect(gfx::RectF panel) const noexcept {
    const float top = panel.y + kHeaderHeight + 4.f;
    const float bottomReserve = activeTab_ == InspectorTab::Tree ? kDetailHeight + 8.f : 8.f;
    return {panel.x + 6.f, top, std::max(0.f, panel.width - 12.f),
            std::max(0.f, panel.bottom() - top - bottomReserve)};
}

gfx::RectF DevToolsInspector::panelDetailRect(gfx::RectF panel) const noexcept {
    return {panel.x + 6.f, panel.bottom() - kDetailHeight - 4.f,
            std::max(0.f, panel.width - 12.f), kDetailHeight};
}

std::string_view DevToolsInspector::roleName(ui::SemanticRole role) noexcept {
    static constexpr std::string_view roles[]{
        "Window",    "Panel",     "Label",      "Button",    "Toggle",    "CheckBox",
        "Radio",     "Segmented", "ComboBox",   "TextInput", "TextArea",  "List",
        "ListItem",  "ScrollArea","Menu",       "MenuItem",  "Dialog",    "NavItem",
        "Slider",    "ProgressBar","TabList",   "Tab",       "Splitter",  "Image",
        "Alert",     "Table",     "TableRow",   "TableCell", "Tree",      "TreeItem",
        "MenuBar",   "ToolBar",   "StatusBar",  "SpinBox",   "Breadcrumb","RichText"};
    static_assert(std::size(roles) == static_cast<std::size_t>(ui::SemanticRole::RichText) + 1);
    const auto idx = static_cast<std::size_t>(role);
    return idx < std::size(roles) ? roles[idx] : "Unknown";
}

std::string DevToolsInspector::formatStates(ui::SemanticStates states) {
    std::vector<std::string_view> out;
    if (states.enabled) out.push_back("enabled");
    if (states.focusable) out.push_back("focusable");
    if (states.focused) out.push_back("focused");
    if (states.checked) out.push_back("checked");
    if (states.selected) out.push_back("selected");
    if (states.expanded) out.push_back("expanded");
    if (states.pressed) out.push_back("pressed");
    return joinTokens(out);
}

std::string DevToolsInspector::formatActions(std::uint32_t actions) {
    using ui::SemanticAction;
    static constexpr std::pair<SemanticAction, std::string_view> table[]{
        {SemanticAction::Click, "Click"},
        {SemanticAction::Focus, "Focus"},
        {SemanticAction::Toggle, "Toggle"},
        {SemanticAction::Select, "Select"},
        {SemanticAction::Expand, "Expand"},
        {SemanticAction::Collapse, "Collapse"},
        {SemanticAction::Increment, "Increment"},
        {SemanticAction::Decrement, "Decrement"},
        {SemanticAction::SetValue, "SetValue"},
        {SemanticAction::SetTextSelection, "SetTextSelection"},
        {SemanticAction::ScrollIntoView, "ScrollIntoView"},
    };
    std::vector<std::string_view> out;
    for (auto [action, name] : table) {
        if (actions & ui::actionBit(action)) out.push_back(name);
    }
    return joinTokens(out);
}

ui::SizeF DevToolsInspector::measure(float availW, float availH) {
    if (!open_) return {0.f, 0.f};
    return sized({std::isfinite(availW) ? availW : 0.f, std::isfinite(availH) ? availH : 0.f});
}

void DevToolsInspector::arrange(ui::RectF box) {
    setBounds(box);
}

ui::Widget* DevToolsInspector::hitTest(float x, float y) {
    if (!open_ || !visible || !ui::contains(clippedBounds, x, y)) return nullptr;
    if (ui::contains(panelRect(), x, y) || inspectMode_) return this;
    return nullptr;
}

bool DevToolsInspector::handleTabBarClick(float x, float y, gfx::RectF panel) {
    const gfx::RectF header{panel.x, panel.y, panel.width, kHeaderHeight};
    if (!ui::contains(header, x, y)) return false;
    if (x >= panel.right() - 28.f) {
        setOpen(false);
        return true;
    }
    const float tabW = std::max(1.f, (panel.width - 32.f) / 3.f);
    const int idx = std::clamp(int((x - panel.x) / tabW), 0, 2);
    activeTab_ = static_cast<InspectorTab>(idx);
    return true;
}

bool DevToolsInspector::handleTreeRowClick(float x, float y, gfx::RectF listBox) {
    if (!ui::contains(listBox, x, y)) return false;
    const auto row = static_cast<std::size_t>(std::floor((y - listBox.y + treeScrollY_) / kRowHeight));
    if (row >= treeEntries_.size()) return false;
    selectedNodeId_ = treeEntries_[row].node->id;
    return true;
}

bool DevToolsInspector::handlePanelClick(float x, float y) {
    const auto panel = panelRect();
    if (!ui::contains(panel, x, y)) return false;
    if (handleTabBarClick(x, y, panel)) return true;
    if (activeTab_ == InspectorTab::Tree) return handleTreeRowClick(x, y, panelListRect(panel));
    return true;
}

bool DevToolsInspector::onPointer(const ui::PointerButtonEvent& event, ui::UiContext&) {
    if (!open_ || !event.pressed || event.button != ui::MouseButton::Left) return false;
    if (handlePanelClick(event.x, event.y)) return true;
    if (!inspectMode_) return false;
    selectedNodeId_ = hitTestSnapshot(event.x, event.y);
    return true;
}

bool DevToolsInspector::onMove(const ui::PointerMoveEvent& event, ui::UiContext&) {
    if (!open_) return false;
    const auto panel = panelRect();
    if (ui::contains(panel, event.x, event.y)) {
        const auto listBox = panelListRect(panel);
        if (activeTab_ == InspectorTab::Tree && ui::contains(listBox, event.x, event.y)) {
            const auto row = static_cast<std::size_t>(std::floor((event.y - listBox.y + treeScrollY_) / kRowHeight));
            hoveredNodeId_ = row < treeEntries_.size() ? treeEntries_[row].node->id : ui::kInvalidNodeId;
        }
        return true;
    }
    if (inspectMode_) hoveredNodeId_ = hitTestSnapshot(event.x, event.y);
    return true;
}

bool DevToolsInspector::onScroll(const ui::ScrollEvent& event, ui::UiContext&) {
    if (!open_ || !ui::contains(panelRect(), event.x, event.y)) return false;
    const float listH = panelListRect(panelRect()).height;
    const float maxScroll = std::max(0.f, float(treeEntries_.size()) * kRowHeight - listH);
    treeScrollY_ = std::clamp(treeScrollY_ + event.deltaY, 0.f, maxScroll);
    return true;
}

bool DevToolsInspector::onKey(const ui::KeyEvent& event, ui::UiContext&) {
    return handleShortcut(event);
}

void DevToolsInspector::paintNodeOverlay(ui::Painter& painter, ui::UiContext& context,
                                         const ui::A11yNode& node, Color stroke, Color fill) const {
    if (!node.bounds.empty()) {
        context.fill(painter, node.bounds, fill, 2.f);
        context.outline(painter, node.bounds, stroke, 2.f, 1.5f);
    }
    if (!node.clippedBounds.empty()) {
        context.outline(painter, node.clippedBounds, kClipStroke, 1.f, 1.f);
    }
    const std::string tag = (node.semanticId.empty() ? formatNodeId(node.id) : node.semanticId) +
                            " " + formatRect(node.bounds);
    const float w = std::min(bounds.width, std::ceil(context.width(tag, 11.f)) + 12.f);
    const auto box = clampBadgeBox(bounds, node.bounds, w, 18.f);
    context.fill(painter, box, kHudBg, 3.f);
    context.outline(painter, box, stroke, 3.f, 1.f);
    context.text(painter, ui::inset(box, 6.f, 0.f), tag, kHudText, 11.f);
}

void DevToolsInspector::paintBoxModel(ui::Painter& painter, ui::UiContext& context) const {
    if (!snapshot_) return;
    if (const auto* hovered = snapshot_->find(hoveredNodeId_); hovered && hoveredNodeId_ != selectedNodeId_) {
        paintNodeOverlay(painter, context, *hovered, kHoveredStroke, kHoveredFill);
    }
    if (const auto* selected = snapshot_->find(selectedNodeId_)) {
        paintNodeOverlay(painter, context, *selected, kHudAccent, kSelectedFill);
    }
}

void DevToolsInspector::paintContrastBadge(ui::Painter& painter, ui::UiContext& context,
                                           const agent::AuditViolation& issue) const {
    gfx::RectF box = issue.bounds;
    if (box.empty() && snapshot_) {
        if (const auto* node = snapshot_->find(issue.nodeId)) box = node->clippedBounds;
    }
    if (box.empty()) return;
    context.outline(painter, box, kDangerStroke, 2.f, 1.5f);
    const std::string text = formatRatioBadge(issue);
    const float w = std::min(bounds.width, std::ceil(context.width(text, 11.f)) + 10.f);
    const auto pill = clampBadgeBox(bounds, box, w, 18.f);
    context.fill(painter, pill, kDangerBg, 3.f);
    context.text(painter, ui::inset(pill, 5.f, 0.f), text, readableText(kDangerBg), 11.f);
}

void DevToolsInspector::paintContrastBadges(ui::Painter& painter, ui::UiContext& context) const {
    for (const auto& issue : lastAudit_.violations) {
        if (issue.audit == "DrawListWcagContrast") paintContrastBadge(painter, context, issue);
    }
}

void DevToolsInspector::paintPanelHeader(ui::Painter& painter, ui::UiContext& context,
                                         gfx::RectF panel) const {
    const gfx::RectF header{panel.x, panel.y, panel.width, kHeaderHeight};
    context.fill(painter, header, kHudHeaderBg, 0.f);
    static constexpr std::array<std::string_view, 3> labels{"Tree", "Contrast", "Perf"};
    const float tabW = std::max(1.f, (panel.width - 32.f) / 3.f);
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const gfx::RectF tab{panel.x + float(i) * tabW + 4.f, panel.y + 4.f,
                             std::max(1.f, tabW - 6.f), kHeaderHeight - 8.f};
        const bool active = static_cast<std::size_t>(activeTab_) == i;
        if (active) context.fill(painter, tab, kHudAccent, 4.f);
        context.text(painter, tab, labels[i], active ? readableText(kHudAccent) : kHudText, 12.f, true);
    }
    const gfx::RectF closeBtn{panel.right() - 26.f, panel.y + 4.f, 22.f, kHeaderHeight - 8.f};
    context.text(painter, closeBtn, "x", kHudMuted, 12.f, true);
}

void DevToolsInspector::paintTreeList(ui::Painter& painter, ui::UiContext& context,
                                      gfx::RectF listBox) const {
    if (listBox.empty()) return;
    painter.pushClip(context.physical(listBox));
    for (std::size_t i = 0; i < treeEntries_.size(); ++i) {
        const float y = listBox.y + float(i) * kRowHeight - treeScrollY_;
        if (y + kRowHeight < listBox.y || y > listBox.bottom()) continue;
        const auto& entry = treeEntries_[i];
        const gfx::RectF row{listBox.x, y, listBox.width, kRowHeight};
        if (entry.node->id == selectedNodeId_) context.fill(painter, row, kSelectedFill, 3.f);
        else if (entry.node->id == hoveredNodeId_) context.fill(painter, row, kHoveredFill, 3.f);
        const float indent = std::min(96.f, float(entry.depth) * 10.f);
        const std::string line = formatNodeId(entry.node->id) + " " +
                                 std::string(roleName(entry.node->role)) + " " +
                                 entry.node->semanticId +
                                 (entry.node->name.empty() ? "" : " \"" + entry.node->name + "\"");
        context.text(painter, {row.x + indent + 4.f, row.y, std::max(0.f, row.width - indent - 6.f), row.height},
                     line, kHudText, 11.f);
    }
    painter.popClip();
}

void DevToolsInspector::paintContrastList(ui::Painter& painter, ui::UiContext& context,
                                          gfx::RectF listBox) const {
    if (listBox.empty()) return;
    if (lastAudit_.violations.empty()) {
        context.text(painter, {listBox.x + 6.f, listBox.y + 6.f, listBox.width - 12.f, 20.f},
                     "0 passive audit violations", kPresentBar, 12.f);
        return;
    }
    painter.pushClip(context.physical(listBox));
    for (std::size_t i = 0; i < lastAudit_.violations.size(); ++i) {
        const float y = listBox.y + float(i) * kRowHeight;
        if (y > listBox.bottom()) break;
        const auto& v = lastAudit_.violations[i];
        const std::string line = v.audit + " [" + v.semanticId + "] " +
                                 formatNumber(v.actual, 2) + "/" + formatNumber(v.required, 2);
        context.text(painter, {listBox.x + 4.f, y, listBox.width - 8.f, kRowHeight},
                     line, kDangerStroke, 11.f);
    }
    painter.popClip();
}

void DevToolsInspector::paintNodeDetails(ui::Painter& painter, ui::UiContext& context,
                                         gfx::RectF detailBox) const {
    if (detailBox.empty()) return;
    context.fill(painter, detailBox, kHudHeaderBg, 4.f);
    context.outline(painter, detailBox, kHudBorder, 4.f, 1.f);
    const ui::NodeId targetId = selectedNodeId_ != ui::kInvalidNodeId ? selectedNodeId_ : hoveredNodeId_;
    const auto* node = snapshot_ ? snapshot_->find(targetId) : nullptr;
    if (!node) {
        context.text(painter, ui::inset(detailBox, 6.f, 6.f), "Hover or click a node to inspect",
                     kHudMuted, 11.f);
        return;
    }
    const std::array<std::string, 5> lines{
        formatNodeId(node->id) + " " + std::string(roleName(node->role)) + " (" + node->semanticId + ")",
        "name: " + node->name,
        "states: " + formatStates(node->states),
        "actions: " + formatActions(node->actions),
        "box: " + formatRect(node->bounds) + " | clip: " + formatRect(node->clippedBounds),
    };
    for (std::size_t i = 0; i < lines.size(); ++i) {
        context.text(painter, {detailBox.x + 6.f, detailBox.y + 4.f + float(i) * 19.f,
                               std::max(0.f, detailBox.width - 12.f), 18.f},
                     lines[i], i == 0 ? kHudAccent : kHudText, 11.f);
    }
}

void DevToolsInspector::paintProfilerSparkline(ui::Painter& painter, ui::UiContext& context,
                                               gfx::RectF graphBox, double scaleMaxUs) const {
    if (graphBox.empty() || profiler_.empty()) return;
    const double maxUs = std::max(1000.0, scaleMaxUs);
    const std::size_t n = profiler_.size();
    const float barW = std::max(1.f, graphBox.width / float(FrameProfiler::kCapacity));
    const float budgetFrac = static_cast<float>(std::clamp(16667.0 / maxUs, 0.0, 1.0));
    const float budgetY = graphBox.bottom() - budgetFrac * graphBox.height;
    context.fill(painter, {graphBox.x, budgetY, graphBox.width, 1.f}, kBudgetLine, 0.f);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& s = profiler_.at(i);
        const float x = graphBox.x + float(i) * barW;
        const float hLayout = float(std::min(1.0, s.layoutUs / maxUs)) * graphBox.height;
        const float hPaint = float(std::min(1.0, s.paintUs / maxUs)) * graphBox.height;
        const float hPresent = float(std::min(1.0, s.presentUs / maxUs)) * graphBox.height;
        float y = graphBox.bottom();
        if (hLayout > 0.f) {
            y -= hLayout;
            context.fill(painter, {x, y, std::max(1.f, barW - 0.5f), hLayout}, kLayoutBar, 0.f);
        }
        if (hPaint > 0.f) {
            y -= hPaint;
            context.fill(painter, {x, y, std::max(1.f, barW - 0.5f), hPaint}, kPaintBar, 0.f);
        }
        if (hPresent > 0.f) {
            y -= hPresent;
            context.fill(painter, {x, y, std::max(1.f, barW - 0.5f), hPresent}, kPresentBar, 0.f);
        }
    }
}

void DevToolsInspector::paintProfilerPanel(ui::Painter& painter, ui::UiContext& context,
                                           gfx::RectF box) const {
    if (box.empty()) return;
    context.fill(painter, box, kHudBg, 5.f);
    context.outline(painter, box, kHudBorder, 5.f, 1.f);
    const auto summary = profiler_.summarize();
    const std::string header = "p50 " + formatNumber(summary.p50TotalUs, 0) + "us  p95 " +
                               formatNumber(summary.p95TotalUs, 0) + "us  p99 " +
                               formatNumber(summary.p99TotalUs, 0) + "us  prims " +
                               formatNumber(summary.avgPrimCount, 0) + "  ret " +
                               std::to_string(summary.latestRetainedHits) + "  dirty " +
                               formatNumber(summary.avgDirtyTiles, 1);
    context.text(painter, {box.x + 6.f, box.y + 4.f, std::max(0.f, box.width - 12.f), 18.f},
                 header, kHudText, 11.f);
    const gfx::RectF graph{box.x + 6.f, box.y + 24.f, std::max(0.f, box.width - 12.f),
                           std::max(0.f, box.height - 30.f)};
    paintProfilerSparkline(painter, context, graph, std::max(summary.maxTotalUs, 16667.0));
}

void DevToolsInspector::paintPanel(ui::Painter& painter, ui::UiContext& context) const {
    const auto panel = panelRect();
    if (panel.empty()) return;
    context.fill(painter, panel, kHudBg, 0.f);
    context.outline(painter, panel, kHudBorder, 0.f, 1.f);
    paintPanelHeader(painter, context, panel);
    const auto listBox = panelListRect(panel);
    if (activeTab_ == InspectorTab::Tree) {
        paintTreeList(painter, context, listBox);
        paintNodeDetails(painter, context, panelDetailRect(panel));
    } else if (activeTab_ == InspectorTab::Contrast) {
        paintContrastList(painter, context, listBox);
    } else {
        paintProfilerPanel(painter, context, listBox);
    }
}

void DevToolsInspector::paintChildren(ui::Painter& painter, ui::UiContext& context) {
    if (open_) ui::Widget::paintChildren(painter, context);
}

void DevToolsInspector::paint(ui::Painter& painter, ui::UiContext& context) {
    if (!open_) return;
    auto current = context.semanticSnapshot();
    if (current && (!snapshot_ || current->revision != snapshot_->revision)) {
        setSnapshot(std::move(current));
    }
    if (showBoxModel_) paintBoxModel(painter, context);
    if (showContrastOverlay_) paintContrastBadges(painter, context);
    paintPanel(painter, context);
    if (showProfiler_ && activeTab_ != InspectorTab::Profiler) {
        paintProfilerPanel(painter, context, profilerStripRect());
    }
}

} // namespace nuski::devtools
