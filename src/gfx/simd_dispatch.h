// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/gfx/types.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace nuski::gfx::simd {

enum class SimdLevel : std::uint8_t {
    Scalar = 0,
    Sse2 = 1,
    Avx2 = 2,
};

struct SpanOps {
    using FillSpanFn = void (*)(std::uint8_t* dst, std::size_t count,
                                std::uint32_t packed) noexcept;
    using BlendSpanConstFn = void (*)(std::uint8_t* dst, std::size_t count,
                                      Rgba8 fbSrc) noexcept;
    using BlendGlyphSpanFn = void (*)(std::uint8_t* dst, const std::uint8_t* mask,
                                      std::size_t count, Rgba8 fbTint, bool darken) noexcept;

    FillSpanFn fillSpan{};
    BlendSpanConstFn blendSpanConst{};
    BlendGlyphSpanFn blendGlyphSpan{};
    SimdLevel level{SimdLevel::Scalar};
};

// Pointer to the 256-byte stem darkening LUT defined in baseline TU (software_backend.cpp).
extern const std::uint8_t* const kGlyphStemDarkeningLut;

// Runtime-dispatched span table and capability API (defined in software_backend.cpp).
const SpanOps& activeSpanOps() noexcept;
const SpanOps& spanOpsFor(SimdLevel level) noexcept;
SimdLevel activeSimdLevel() noexcept;
bool simdLevelSupported(SimdLevel level) noexcept;
bool setSimdLevel(SimdLevel level) noexcept;
void resetSimdLevel() noexcept;
std::optional<SimdLevel> parseSimdEnv(std::string_view value) noexcept;
std::string_view simdLevelName(SimdLevel level) noexcept;

// Isolated AVX2 TU entrypoints (defined strictly in software_spans_avx2.cpp).
bool avx2KernelsAvailable() noexcept;
void fillSpanAvx2(std::uint8_t* dst, std::size_t count, std::uint32_t packed) noexcept;
void blendSpanConstAvx2(std::uint8_t* dst, std::size_t count, Rgba8 fbSrc) noexcept;
void blendGlyphSpanAvx2(std::uint8_t* dst, const std::uint8_t* mask, std::size_t count,
                        Rgba8 fbTint, bool darken) noexcept;

} // namespace nuski::gfx::simd
