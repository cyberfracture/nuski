// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/theme.h>
#include <nuski/gfx/painter.h>
#include <nuski/ui/ui_context.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::holo {

enum class AnnotationAlign : std::uint8_t {
    Left = 0,
    Center = 1,
    Right = 2
};

enum AnnotationFlags : std::uint8_t {
    AnnotNone = 0u,
    AnnotHalo = 1u << 0,     // 4-offset paper knockout halo behind glyph text
    AnnotPill = 1u << 1,     // Hairline-outlined paper pill behind text
    AnnotAnchored = 1u << 2, // 8-position Imhof greedy placement around anchor (x, y)
    AnnotMono = 1u << 3,     // Monospace / tabular hint
    AnnotBold = 1u << 4,     // Semi-bold / bold weight
    AnnotClip = 1u << 5      // Clip/elide to maxW
};

enum class AnnotationMarker : std::uint8_t {
    HollowCircle = 0,
    SolidDot = 1,
    Diamond = 2,
    Crosshair = 3,
    Square = 4
};

// Retained per-viewport vector & TrueType annotation stream.
// All coordinates are in framebuffer pixels (automatically scaled by 1/dpiScale at paint time).
struct AnnotationList {
    struct LabelCmd {
        float x{};
        float y{};
        float maxW{0.0f};
        float fontSize{10.5f};
        float anchorOffset{6.0f};
        std::uint8_t align{0};
        std::uint8_t priority{1};
        std::uint8_t flags{0};
        Color color{};
        Color haloColor{};
        std::uint32_t textOff{};
        std::uint32_t textLen{};
    };

    struct LeaderCmd {
        float x0{};
        float y0{};
        float x1{};
        float y1{};
        float width{0.85f};
        Color color{};
        bool dashed{false};
    };

    struct MarkerCmd {
        float cx{};
        float cy{};
        float radius{2.8f};
        Color stroke{};
        Color fill{};
        AnnotationMarker shape{AnnotationMarker::HollowCircle};
    };

    struct RuleCmd {
        float x0{};
        float y0{};
        float x1{};
        float y1{};
        float width{0.75f};
        Color color{};
    };

    std::string textArena;
    std::vector<LabelCmd> labels;
    std::vector<LeaderCmd> leaders;
    std::vector<MarkerCmd> markers;
    std::vector<RuleCmd> rules;

    void clear() noexcept;
    bool empty() const noexcept;
    std::string_view textOf(const LabelCmd& cmd) const noexcept;

    void addLabel(float x, float y, std::string_view text, Color color,
                  float fontSize = 10.5f,
                  AnnotationAlign align = AnnotationAlign::Left,
                  std::uint8_t flags = AnnotNone,
                  Color haloColor = {255, 255, 255, 255},
                  float maxW = 0.0f,
                  std::uint8_t priority = 1);

    void addAnchoredLabel(float anchorX, float anchorY, std::string_view text,
                          Color color, Color haloColor,
                          float fontSize = 10.0f,
                          std::uint8_t priority = 1,
                          float offsetPx = 6.0f,
                          std::uint8_t extraFlags = AnnotHalo);

    void addLeader(float x0, float y0, float x1, float y1, Color color,
                   float width = 0.85f, bool dashed = false);

    void addMarker(float cx, float cy, float radius, AnnotationMarker shape,
                   Color stroke, Color fill);

    void addRule(float x0, float y0, float x1, float y1, Color color,
                 float width = 0.75f);
};

// Replays retained vector rules, leaders, markers, and Imhof collision-placed
// native TrueType labels onto `p` inside `viewportBounds` (logical px).
void renderAnnotations(gfx::Painter& p, ui::UiContext& c,
                       const AnnotationList& list,
                       gfx::RectF viewportBounds,
                       unsigned fbWidth, unsigned fbHeight);

} // namespace nuski::holo
