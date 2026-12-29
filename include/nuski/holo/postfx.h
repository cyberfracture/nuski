// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/holo/fb.h"

#include <cstdint>
#include <span>
#include <vector>

namespace nuski::holo {

struct PostFxConfig {
    bool afterglow{false};
    std::uint8_t decayQ8{196};
    bool scanlines{false};
    std::uint8_t scanlineMul{212};
    bool loupe{false};
    float loupeX{-1.f};
    float loupeY{-1.f};
    float loupeZoom{2.5f};
};

// Blends CRT phosphor persistence into `curr` decaying toward `bg` and updates `prev`.
void applyAfterglow(std::span<std::uint8_t> curr, std::vector<std::uint8_t>& prev,
                    Rgb8 bg, std::uint8_t decayQ8);

// Renders a circular optical magnifying loupe centered at `(cx, cy)` inside `fb`.
void applyLoupe(HoloFb& fb, float cx, float cy, Rgb8 rim, Rgb8 highlight, float zoom = 2.5f);

// Runs the full post-FX optical chain (afterglow -> micro-scanlines -> loupe).
void applyPostFx(HoloFb& fb, std::vector<std::uint8_t>& afterglowBuf,
                 const PostFxConfig& cfg, const HoloPalette& pal);

} // namespace nuski::holo
