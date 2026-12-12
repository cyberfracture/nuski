#pragma once

#include <nuski/core/json.h>
#include <nuski/ui/ui_context.h>

namespace nuski::agent {

struct AuditViolation {
    std::string audit, semanticId, message;
    double actual{}, required{};
};

struct AuditReport {
    bool passed{true};
    std::vector<AuditViolation> violations;
    core::JsonValue toJson() const;
};

// On the UI thread, immediately after RenderFrame. Scroll probes dispatch real
// wheel events and restore the scroll position before examining the next node.
AuditReport runAudits(ui::Widget& root, ui::UiContext& context, const gfx::DrawList& frame);

} // namespace nuski::agent
