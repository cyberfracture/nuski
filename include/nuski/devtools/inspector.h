// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/agent/audits.h>
#include <nuski/ui/semantics.h>
#include <nuski/ui/ui_context.h>
#include <nuski/ui/widget.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::devtools {

struct FrameSample {
    double layoutUs{0.0};
    double paintUs{0.0};
    double presentUs{0.0};
    std::uint32_t primCount{0};
    std::uint64_t retainedHits{0};
    std::uint32_t dirtyTiles{0};

    constexpr double totalUs() const noexcept { return layoutUs + paintUs + presentUs; }
};

struct ProfilerSummary {
    std::size_t count{0};
    double p50TotalUs{0.0};
    double p95TotalUs{0.0};
    double p99TotalUs{0.0};
    double maxTotalUs{0.0};
    double avgLayoutUs{0.0};
    double avgPaintUs{0.0};
    double avgPresentUs{0.0};
    double avgPrimCount{0.0};
    double avgDirtyTiles{0.0};
    std::uint64_t latestRetainedHits{0};
};

class FrameProfiler {
public:
    static constexpr std::size_t kCapacity = 240;

    void push(const FrameSample& sample) noexcept;
    void clear() noexcept;

    std::size_t size() const noexcept { return count_; }
    static constexpr std::size_t capacity() noexcept { return kCapacity; }
    bool empty() const noexcept { return count_ == 0; }
    std::uint64_t totalRecorded() const noexcept { return totalRecorded_; }

    // Index 0 is the oldest retained sample; size() - 1 is the newest.
    const FrameSample& at(std::size_t chronologicalIndex) const;
    const FrameSample& latest() const;

    ProfilerSummary summarize() const;
    static double percentile(std::span<const double> sortedValues, double p) noexcept;

private:
    std::array<FrameSample, kCapacity> ring_{};
    std::size_t head_{0};
    std::size_t count_{0};
    std::uint64_t totalRecorded_{0};
};

enum class InspectorTab : std::uint8_t { Tree, Contrast, Profiler };

// Live F12 DevTools HUD overlay. Marked isDevToolsOverlay = true so it is
// excluded from application SemanticSnapshots, AgentBridge queries, and audits.
class DevToolsInspector : public ui::Widget {
public:
    DevToolsInspector();

    bool handleShortcut(const ui::KeyEvent& event);
    void bindShortcut(ui::UiContext& context);

    void toggle() noexcept { setOpen(!open_); }
    void setOpen(bool open) noexcept;
    bool isOpen() const noexcept { return open_; }

    void setInspectMode(bool enabled) noexcept { inspectMode_ = enabled; }
    bool inspectMode() const noexcept { return inspectMode_; }

    void setShowBoxModel(bool show) noexcept { showBoxModel_ = show; }
    bool showBoxModel() const noexcept { return showBoxModel_; }

    void setShowContrastOverlay(bool show) noexcept { showContrastOverlay_ = show; }
    bool showContrastOverlay() const noexcept { return showContrastOverlay_; }

    void setShowProfiler(bool show) noexcept { showProfiler_ = show; }
    bool showProfiler() const noexcept { return showProfiler_; }

    void setActiveTab(InspectorTab tab) noexcept { activeTab_ = tab; }
    InspectorTab activeTab() const noexcept { return activeTab_; }

    // Ingests a committed frame and runs strictly read-only auditPassive(...).
    void updateFrame(const gfx::DrawList& frame,
                     std::shared_ptr<const ui::SemanticSnapshot> snapshot,
                     std::span<const std::uint8_t> rgbaPixels,
                     unsigned width,
                     unsigned height,
                     const ui::UiContext* context = nullptr);

    void setSnapshot(std::shared_ptr<const ui::SemanticSnapshot> snapshot);
    const std::shared_ptr<const ui::SemanticSnapshot>& snapshot() const noexcept { return snapshot_; }
    const agent::AuditReport& lastAudit() const noexcept { return lastAudit_; }

    void recordFrameSample(const FrameSample& sample) noexcept { profiler_.push(sample); }
    FrameProfiler& profiler() noexcept { return profiler_; }
    const FrameProfiler& profiler() const noexcept { return profiler_; }

    ui::NodeId hoveredNodeId() const noexcept { return hoveredNodeId_; }
    ui::NodeId selectedNodeId() const noexcept { return selectedNodeId_; }
    void selectNode(ui::NodeId id) noexcept { selectedNodeId_ = id; }
    ui::NodeId hitTestSnapshot(float x, float y) const noexcept;

    gfx::RectF panelRect() const noexcept;
    gfx::RectF profilerStripRect() const noexcept;

    static std::string_view roleName(ui::SemanticRole role) noexcept;
    static std::string formatStates(ui::SemanticStates states);
    static std::string formatActions(std::uint32_t actions);

    ui::SizeF measure(float availW, float availH) override;
    void arrange(ui::RectF box) override;
    ui::Widget* hitTest(float x, float y) override;
    void paint(ui::Painter& painter, ui::UiContext& context) override;
    bool onPointer(const ui::PointerButtonEvent& event, ui::UiContext& context) override;
    bool onMove(const ui::PointerMoveEvent& event, ui::UiContext& context) override;
    bool onScroll(const ui::ScrollEvent& event, ui::UiContext& context) override;
    bool onKey(const ui::KeyEvent& event, ui::UiContext& context) override;

protected:
    void paintChildren(ui::Painter& painter, ui::UiContext& context) override;

private:
    struct TreeEntry {
        const ui::A11yNode* node{};
        std::uint32_t depth{};
    };

    void rebuildTreeEntries();
    gfx::RectF panelListRect(gfx::RectF panel) const noexcept;
    gfx::RectF panelDetailRect(gfx::RectF panel) const noexcept;
    bool handlePanelClick(float x, float y);
    bool handleTabBarClick(float x, float y, gfx::RectF panel);
    bool handleTreeRowClick(float x, float y, gfx::RectF listBox);
    void paintBoxModel(ui::Painter& painter, ui::UiContext& context) const;
    void paintNodeOverlay(ui::Painter& painter, ui::UiContext& context,
                          const ui::A11yNode& node, Color stroke, Color fill) const;
    void paintContrastBadges(ui::Painter& painter, ui::UiContext& context) const;
    void paintContrastBadge(ui::Painter& painter, ui::UiContext& context,
                            const agent::AuditViolation& issue) const;
    void paintPanel(ui::Painter& painter, ui::UiContext& context) const;
    void paintPanelHeader(ui::Painter& painter, ui::UiContext& context, gfx::RectF panel) const;
    void paintTreeList(ui::Painter& painter, ui::UiContext& context, gfx::RectF listBox) const;
    void paintContrastList(ui::Painter& painter, ui::UiContext& context, gfx::RectF listBox) const;
    void paintNodeDetails(ui::Painter& painter, ui::UiContext& context, gfx::RectF detailBox) const;
    void paintProfilerPanel(ui::Painter& painter, ui::UiContext& context, gfx::RectF box) const;
    void paintProfilerSparkline(ui::Painter& painter, ui::UiContext& context, gfx::RectF graphBox,
                                double scaleMaxUs) const;

    bool open_{false};
    bool inspectMode_{true};
    bool showBoxModel_{true};
    bool showContrastOverlay_{true};
    bool showProfiler_{true};
    InspectorTab activeTab_{InspectorTab::Tree};
    float treeScrollY_{0.0f};
    ui::NodeId hoveredNodeId_{ui::kInvalidNodeId};
    ui::NodeId selectedNodeId_{ui::kInvalidNodeId};
    std::shared_ptr<const ui::SemanticSnapshot> snapshot_;
    std::vector<TreeEntry> treeEntries_;
    agent::AuditReport lastAudit_;
    FrameProfiler profiler_;
};

} // namespace nuski::devtools
