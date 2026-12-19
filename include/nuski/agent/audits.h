#pragma once

#include <nuski/core/json.h>
#include <nuski/ui/semantics.h>
#include <nuski/ui/ui_context.h>

#include <cstdint>
#include <span>

namespace nuski::agent {

struct AuditViolation {
    std::string audit, semanticId, message;
    double actual{}, required{};
    ui::NodeId nodeId{ui::kInvalidNodeId};
    gfx::RectF bounds{};
};

struct AuditReport {
    bool passed{true};
    std::vector<AuditViolation> violations;
    core::JsonValue toJson() const;
};

// 100% read-only audit operating strictly on a committed DrawList, immutable
// SemanticSnapshot, and RGBA8 framebuffer pixels. Dispatches zero events and
// mutates zero widget or UiContext state.
AuditReport auditPassive(const gfx::DrawList& frame,
                         const ui::SemanticSnapshot& snapshot,
                         std::span<const std::uint8_t> rgbaPixels,
                         unsigned width,
                         unsigned height,
                         const ui::UiContext* context = nullptr);

// On the UI thread, immediately after RenderFrame. Scroll probes dispatch real
// wheel events and restore the scroll position before examining the next node.
AuditReport runAudits(ui::Widget& root, ui::UiContext& context, const gfx::DrawList& frame);

} // namespace nuski::agent
