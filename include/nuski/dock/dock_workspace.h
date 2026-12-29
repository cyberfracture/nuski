// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/json.h>
#include <nuski/ui/layout.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace nuski::dock {

inline constexpr std::uint32_t kLayoutSchemaVersion = 1;
inline constexpr std::size_t kMaxDockDepth = 16;
inline constexpr std::uint16_t kMinRatioQ16 = 6554;
inline constexpr std::uint16_t kMaxRatioQ16 = 58982;
inline constexpr std::uint16_t kDefaultRatioQ16 = 32768;

enum class DockZone : std::uint8_t {
    None = 0,
    Center,
    North,
    South,
    East,
    West,
    TabBefore,
};

struct DockNode;

struct DockSplit {
    ui::Direction axis{ui::Direction::Row};
    std::uint16_t ratioQ16{kDefaultRatioQ16};
    std::unique_ptr<DockNode> first;
    std::unique_ptr<DockNode> second;
};

struct DockTabs {
    std::string activePanelId;
    std::vector<std::string> panelIds;
    std::uint64_t leafId{0};
};

struct DockNode {
    using Split = DockSplit;
    using Tabs = DockTabs;

    std::variant<Split, Tabs> data;

    bool isSplit() const noexcept { return std::holds_alternative<Split>(data); }
    bool isTabs() const noexcept { return std::holds_alternative<Tabs>(data); }
    Split* asSplit() noexcept { return std::get_if<Split>(&data); }
    const Split* asSplit() const noexcept { return std::get_if<Split>(&data); }
    Tabs* asTabs() noexcept { return std::get_if<Tabs>(&data); }
    const Tabs* asTabs() const noexcept { return std::get_if<Tabs>(&data); }

    static std::unique_ptr<DockNode> makeSplit(ui::Direction axis, std::uint16_t ratioQ16,
                                               std::unique_ptr<DockNode> first,
                                               std::unique_ptr<DockNode> second);
    static std::unique_ptr<DockNode> makeTabs(std::string activePanelId,
                                              std::vector<std::string> panelIds,
                                              std::uint64_t leafId = 0);
    static std::unique_ptr<DockNode> clone(const DockNode* node);
};

std::uint16_t ratioToQ16(float ratio) noexcept;
float q16ToRatio(std::uint16_t ratioQ16) noexcept;

struct DockDropTarget {
    DockZone zone{DockZone::None};
    std::string targetPanelId;
    std::size_t tabIndex{0};
    gfx::RectF previewBounds{};
    gfx::RectF leafBounds{};
    bool outsideWorkspace{false};

    bool valid() const noexcept { return zone != DockZone::None && !targetPanelId.empty(); }
};

struct DockPanelInfo {
    std::string id;
    std::string title;
    bool closable{true};
    ui::Widget* widget{nullptr};
};

// Optional per-workspace palette. Panel widgets still receive the UI theme.
struct DockChromeStyle {
    bool useCustomColors = false;
    ThemeTokens colors{};
    float tabRadius = 4.f;
    float tabFontSize = 13.f;
    bool showTabStrip = true;
    bool showLeafBorder = true;
};

class DockWorkspace : public ui::Widget {
public:
    using TearOffCallback = std::function<void(std::string panelId, std::unique_ptr<ui::Widget>)>;

    static constexpr float kTabStripHeight = 32.f;
    static constexpr float kSplitterThickness = 6.f;

    DockWorkspace();
    ~DockWorkspace() override;

    bool registerPanel(std::string id, std::string title, std::unique_ptr<ui::Widget> widget,
                       bool closable = true);
    bool addPanel(std::string id, std::string title, std::unique_ptr<ui::Widget> widget,
                  std::string_view targetPanelId = {}, DockZone zone = DockZone::Center,
                  bool closable = true);
    bool splitPanel(std::string_view targetId, std::string_view newPanelId,
                    ui::Direction axis, float ratio = 0.5f);
    bool setActivePanel(std::string_view id);
    void setChromeStyle(DockChromeStyle style);
    const DockChromeStyle& chromeStyle() const noexcept { return chrome_; }
    bool setPanelTitle(std::string_view id, std::string_view title);
    // Omit the dock background behind this panel's content while its tab is
    // active. The widget still paints. This belongs to the panel, not layout JSON.
    // Returns false for unknown ids. See UiContext::setTransparentRoot.
    bool setPanelTransparent(std::string_view id, bool transparent = true);
    // Hide or show the tab strip when this panel is the sole occupant of a leaf.
    // Multi-panel tabbed leaves always show their tab strip so tabs stay switchable.
    // This belongs to the panel, not layout JSON. Returns false for unknown ids.
    bool setPanelTabStripVisible(std::string_view id, bool showTabStrip = true);
    bool closePanel(std::string_view id, bool force = false);
    bool movePanel(std::string_view panelId, std::string_view targetPanelId, DockZone zone);

    const DockNode* rootNode() const noexcept { return root_.get(); }
    std::size_t panelCount() const noexcept { return panels_.size(); }
    bool hasPanel(std::string_view id) const noexcept;
    bool isPanelDocked(std::string_view id) const noexcept;
    ui::Widget* panelWidget(std::string_view id) const noexcept;
    std::optional<DockPanelInfo> panelInfo(std::string_view id) const;
    std::string_view activePanelId() const noexcept { return activePanelId_; }
    gfx::RectF leafBoundsForPanel(std::string_view id) const;
    gfx::RectF tabBoundsForPanel(std::string_view id) const;
    std::vector<gfx::RectF> splitterHandleBounds() const;
    DockDropTarget hitTestDropZone(float x, float y, std::string_view draggedPanelId = {}) const;
    bool isDraggingTab() const noexcept { return dragMode_ == DragMode::TabDragging; }
    bool isDraggingSplitter() const noexcept { return dragMode_ == DragMode::Splitter; }
    const DockDropTarget& activeDropTarget() const noexcept { return dropTarget_; }

    void setOnTearOff(TearOffCallback callback);
    Signal<std::string> activePanelChanged;
    Signal<std::string> panelClosed;
    Signal<std::string> tabDoubleClicked;
    Signal<std::string, float, float> tabContextMenuRequested; // Panel id and logical pointer position
    Signal<> layoutChanged;

    core::JsonValue saveLayoutJson() const;
    std::string saveLayoutJsonString(unsigned indent = 2) const;
    bool restoreLayoutJson(const core::JsonValue& json);
    bool restoreLayoutJson(std::string_view jsonText);
    bool restoreLayoutJson(const std::string& jsonText) {
        return restoreLayoutJson(std::string_view(jsonText));
    }
    bool restoreLayoutJson(const char* jsonText) {
        return jsonText != nullptr && restoreLayoutJson(std::string_view(jsonText));
    }

    gfx::SizeF measure(float availW, float availH) override;
    void arrange(gfx::RectF box) override;
    ui::Widget* hitTest(float x, float y) override;
    window::CursorShape cursorShape() const override;
    void paint(gfx::Painter& p, ui::UiContext& c) override;
    void paintForeground(gfx::Painter& p, ui::UiContext& c) override;
    bool onPointer(const window::PointerButtonEvent& e, ui::UiContext& c) override;
    bool onMove(const window::PointerMoveEvent& e, ui::UiContext& c) override;
    void onCancel() override;
    bool onKey(const window::KeyEvent& e, ui::UiContext& c) override;

private:
    struct PanelRecord {
        std::string id;
        std::string title;
        bool closable{true};
        ui::Widget* widget{nullptr};
        std::unique_ptr<ui::Widget> parked;
        bool transparent{};
        bool tabStripVisible{true};
    };

    struct CommittedTab {
        std::string panelId;
        gfx::RectF tabRect;
        gfx::RectF closeRect;
    };

    struct CommittedLeaf {
        std::uint64_t leafId{0};
        std::string activePanelId;
        gfx::RectF bounds;
        gfx::RectF tabStripBounds;
        gfx::RectF contentBounds;
        std::vector<CommittedTab> tabs;
    };

    struct CommittedSplitter {
        std::vector<std::uint8_t> path;
        ui::Direction axis{ui::Direction::Row};
        gfx::RectF parentBounds;
        gfx::RectF handleBounds;
        std::uint16_t ratioQ16{kDefaultRatioQ16};
    };

    enum class DragMode : std::uint8_t {
        None = 0,
        Splitter,
        TabPending,
        TabDragging,
        CloseButton,
    };

    std::uint64_t nextLeafId() noexcept { return ++nextLeafId_; }
    void assignMissingLeafIds(DockNode* node);
    bool validateCandidateTree(const DockNode* node) const;
    bool commitCandidate(std::unique_ptr<DockNode> candidate, std::string focusPanel = {});
    std::unique_ptr<ui::Widget> detachPanel(const std::string& id);
    bool canSplitPanel(std::string_view targetId, std::string_view newPanelId, float ratio) const;
    bool resolveMoveTarget(std::string_view panelId, std::string_view targetPanelId,
                           DockZone zone, std::string& effectiveTarget) const;
    void syncLeafVisibility(const DockTabs& tabs);
    std::string_view panelTitle(std::string_view id) const;
    void reconcileHosts();
    void collectLeafHostMap(const DockNode* node,
                            std::unordered_map<std::uint64_t, const DockTabs*>& out) const;
    ui::Widget* findLeafHost(std::uint64_t leafId) const;
    ui::Widget& ensureLeafHost(std::uint64_t leafId);
    void removeUnusedHosts(const std::unordered_map<std::uint64_t, const DockTabs*>& activeLeaves);
    void parkUnplacedPanels(const std::unordered_map<std::string, std::uint64_t>& panelLeaf);
    void placeDockedPanels(const DockNode* node);
    void syncActivePanelId(std::string_view preferred);

    void arrangeNode(const DockNode& node, gfx::RectF box, std::vector<std::uint8_t>& path);
    bool leafShowsTabStrip(const DockTabs& tabs) const noexcept;
    void arrangeLeaf(const DockTabs& tabs, gfx::RectF box);
    void layoutTabStrip(CommittedLeaf& leaf) const;

    const CommittedSplitter* findSplitterAt(float x, float y) const;
    const CommittedLeaf* findLeafAt(float x, float y) const;
    const CommittedTab* findTabAt(const CommittedLeaf& leaf, float x, float y) const;
    DockDropTarget hitTestTabStrip(const CommittedLeaf& leaf, float x,
                                   std::string_view draggedPanelId) const;
    DockDropTarget hitTestLeafBody(const CommittedLeaf& leaf, float x, float y,
                                   std::string_view draggedPanelId) const;

    const ThemeTokens& chromeColors(const ui::UiContext& c) const noexcept;
    bool handleTabPress(const CommittedTab& tab, const window::PointerButtonEvent& e);
    bool transparentContent(const CommittedLeaf& leaf) const noexcept;
    void paintLeafChrome(gfx::Painter& p, ui::UiContext& c, const CommittedLeaf& leaf) const;
    void paintTab(gfx::Painter& p, ui::UiContext& c, const CommittedTab& tab,
                  bool active, bool isHovered) const;
    void paintTabCloseButton(gfx::Painter& p, ui::UiContext& c, const CommittedTab& tab) const;
    void paintSplitter(gfx::Painter& p, ui::UiContext& c, const CommittedSplitter& s) const;

    bool beginSplitterDrag(const CommittedSplitter& splitter);
    bool beginTabPress(const CommittedTab& tab, float x, float y);
    bool updateSplitterDrag(float x, float y);
    bool updateTabDrag(float x, float y);
    bool finishPointerDrag(float x, float y);
    bool finishTabDrag(float x, float y);
    bool finishCloseButton(float x, float y);
    void clearHoverState() noexcept;
    void updateHoverState(float x, float y);
    void performTearOff(std::string panelId);
    const DockTabs* resolveKeyboardLeaf(const ui::UiContext& c) const;
    bool stepActiveLeafTab(const DockTabs& leaf, window::Key key);
    void resetDragState() noexcept;

    std::unique_ptr<DockNode> root_;
    std::map<std::string, PanelRecord, std::less<>> panels_;
    std::unordered_map<std::uint64_t, ui::Widget*> leafHosts_;
    std::vector<CommittedLeaf> committedLeaves_;
    std::vector<CommittedSplitter> committedSplitters_;
    std::string activePanelId_;
    std::uint64_t nextLeafId_{0};

    DragMode dragMode_{DragMode::None};
    std::vector<std::uint8_t> dragSplitterPath_;
    ui::Direction dragSplitterAxis_{ui::Direction::Row};
    gfx::RectF dragSplitterParentBounds_{};
    std::string dragPanelId_;
    std::string pendingClosePanelId_;
    gfx::Vec2 dragStart_{};
    gfx::Vec2 dragPos_{};
    DockDropTarget dropTarget_{};

    bool hasHoveredSplitter_{false};
    std::vector<std::uint8_t> hoveredSplitterPath_;
    ui::Direction hoveredSplitterAxis_{ui::Direction::Row};
    std::string hoveredTabId_;
    std::string hoveredCloseId_;

    DockChromeStyle chrome_;
    TearOffCallback onTearOff_;
};

} // namespace nuski::dock
