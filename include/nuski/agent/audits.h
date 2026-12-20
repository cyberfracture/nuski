// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/json.h>
#include <nuski/ui/semantics.h>
#include <nuski/ui/ui_context.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nuski::agent {

struct AuditOptions {
    bool strictSemanticIds{false};
    bool checkDuplicateSemanticIds{false};
    double minTargetSizePx{24.0};
};

struct AuditViolation {
    std::string audit{};
    std::string semanticId{};
    std::string message{};
    double actual{};
    double required{};
    ui::NodeId nodeId{ui::kInvalidNodeId};
    gfx::RectF bounds{};
    ui::NodeId relatedNodeId{ui::kInvalidNodeId};
    std::string relatedSemanticId{};
    gfx::RectF relatedBounds{};
    std::string hintCode{};
    std::string hint{};
    core::JsonValue::Object details{};
};

struct AuditReport {
    bool passed{true};
    bool incomplete{false};
    std::string incompleteReason{};
    std::vector<AuditViolation> violations;
    core::JsonValue toJson() const;
};

struct SweepConfig {
    std::vector<unsigned> widths{360, 480, 768, 1280};
    std::vector<float> scales{1.0f};
    std::vector<Theme> themes{Theme::Daylight};
    std::vector<ui::LayoutDirection> directions{ui::LayoutDirection::Ltr};
    unsigned height{720};
    bool shrinkBreakingWidth{true};
    unsigned minShrinkWidth{240};
    std::size_t maxConfigs{32};
    AuditOptions auditOptions{};
};

struct SweepFailure {
    unsigned width{};
    unsigned height{};
    float scale{1.0f};
    Theme theme{Theme::Daylight};
    ui::LayoutDirection direction{ui::LayoutDirection::Ltr};
    AuditReport report;
    std::optional<unsigned> breakingWidth;
    std::optional<AuditViolation> culprit;
};

struct SweepReport {
    bool passed{true};
    std::size_t configsEvaluated{};
    bool truncated{false};
    std::vector<SweepFailure> failures;
    core::JsonValue toJson() const;
};

SweepReport runAuditSweep(ui::Widget& root, ui::UiContext& context,
                          const SweepConfig& config = {});

// 100% read-only audit operating strictly on a committed DrawList, immutable
// SemanticSnapshot, and RGBA8 framebuffer pixels. Dispatches zero events and
// mutates zero widget or UiContext state.
AuditReport auditPassive(const gfx::DrawList& frame,
                         const ui::SemanticSnapshot& snapshot,
                         std::span<const std::uint8_t> rgbaPixels,
                         unsigned width,
                         unsigned height,
                         const ui::UiContext* context,
                         const AuditOptions& options);

AuditReport auditPassive(const gfx::DrawList& frame,
                         const ui::SemanticSnapshot& snapshot,
                         std::span<const std::uint8_t> rgbaPixels,
                         unsigned width,
                         unsigned height,
                         const ui::UiContext* context = nullptr);

// On the UI thread, immediately after RenderFrame. Scroll probes dispatch real
// wheel events and restore the scroll position before examining the next node.
AuditReport runAudits(ui::Widget& root,
                      ui::UiContext& context,
                      const gfx::DrawList& frame,
                      const AuditOptions& options);

AuditReport runAudits(ui::Widget& root, ui::UiContext& context, const gfx::DrawList& frame);

} // namespace nuski::agent
