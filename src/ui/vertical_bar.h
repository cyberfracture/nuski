// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/ui_context.h>

#include <algorithm>
#include <utility>

namespace nuski::ui::detail {
// Compact embedded editors and popup lists own their own scroll offsets. Keep the
// gutter, hit area, drag mapping and painted thumb in the same logical coordinates.
struct VerticalBar {
    static constexpr float gutter = 12;
    RectF track{}, thumb{};
    float maximum{};

    VerticalBar(RectF box, float range, float offset) {
        if (range <= 0 || box.width < gutter || box.height < 6) return;
        maximum = range;
        track = {box.right() - gutter, box.y, gutter, box.height};
        const float length = std::clamp(box.height * box.height / (box.height + range),
                                        std::min(18.f, box.height / 2), box.height - 1);
        const float travel = box.height - length;
        thumb = {track.x, track.y + travel * std::clamp(offset / range, 0.f, 1.f), gutter, length};
    }

    bool pointer(const PointerButtonEvent& e, float& grab) const {
        if (e.button != MouseButton::Left) return false;
        if (!e.pressed) return std::exchange(grab, -1.f) >= 0;
        if (!contains(track, e.x, e.y)) return false;
        grab = contains(thumb, e.x, e.y) ? e.y - thumb.y : thumb.height / 2;
        return true;
    }

    float offsetAt(float y, float grab) const {
        const float fraction = (y - track.y - grab) / std::max(1.f, track.height - thumb.height);
        return maximum * std::clamp(fraction, 0.f, 1.f);
    }

    void paint(Painter& p, UiContext& c, bool dragging) const {
        if (track.empty()) return;
        c.fill(p, track, c.theme.surfaceSunken);
        const auto ink = dragging ? c.theme.accent : c.theme.scrollbar;
        c.fill(p, inset(thumb, 2, 1), ensureContrast(ink, c.theme.surfaceSunken, 3.0), c.itemRadius(3));
    }
};
} // namespace nuski::ui::detail
