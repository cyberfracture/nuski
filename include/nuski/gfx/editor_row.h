// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <algorithm>
#include <nuski/gfx/text_layout.h>
#include <optional>
namespace nuski::gfx {
// Shared byte ↔ logical-pixel mapping for a shaped editor row. A fixed-width
// editor can retain its fast path for ASCII. Tabs need separate tab stops.
struct EditorRow {
  ShapedRun run;
  double scale{};
  static std::optional<EditorRow> shape(std::string_view s,
                                        const FontCollection &fonts,
                                        double size, double scale) {
    if (s.empty() || s.size() > 16384 || s.find('\t') != s.npos || scale <= 0)
      return {};
    auto complex = [](unsigned char ch) { return ch >= 0xd6; };
    if (std::none_of(s.begin(), s.end(), complex))
      return {};
    return EditorRow{TextLayout::shape(s, fonts, size, scale), scale};
  }
  double caret(std::size_t offset) const {
    return double(run.caretX26_6(offset)) / (64.0 * scale);
  }
  std::size_t hit(double x) const { return run.hitTest(x * scale); }
  std::vector<SelectionRect> selection(std::size_t a, std::size_t b) const {
    auto rects = run.selectionRects(a, b);
    for (auto &rect : rects) {
      rect.x0 /= scale;
      rect.x1 /= scale;
    }
    return rects;
  }
  std::size_t step(std::size_t byte, bool left) const {
    return run.visualStepCaret(byte, left ? -1 : 1);
  }
};
} // namespace nuski::gfx
