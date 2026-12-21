// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/font.h>
#include <nuski/gfx/types.h>

namespace nuski::ui::detail {

// The box, font size and resulting baseline are all in physical pixels.
inline float centeredBaseline(gfx::RectF box, const gfx::FontMetrics& metrics, float px) noexcept {
    const float offset = metrics.units_per_em
        ? float(metrics.ascent + metrics.descent) * px / metrics.units_per_em
        : 0.7f * px;
    return box.y + (box.height + offset) * 0.5f;
}

} // namespace nuski::ui::detail
