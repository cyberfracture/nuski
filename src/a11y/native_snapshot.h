// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/a11y/uia_bridge.h>

namespace nuski::a11y::detail {
inline bool protectedNode(const ui::A11yNode& node) {
    return node.sensitive || password(node);
}

// A late announcement from a deleted node no longer has a verifiable source.
inline bool canAnnounce(const ui::SemanticSnapshot& next, const ui::A11yAnnouncement& announcement) {
    const auto* node = next.find(announcement.sourceId ? announcement.sourceId : next.rootId);
    return node && !protectedNode(*node);
}
} // namespace nuski::a11y::detail
