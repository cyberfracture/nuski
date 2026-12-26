// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/font.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace properties {

inline void require(bool ok, const char* property) {
    if (!ok) throw std::runtime_error(property);
}

// One character per operation lets a reduced case go directly into CTest or the
// command line. Use the standardized engine output, independent of STL distributions.
inline std::string generate(std::string_view alphabet, std::uint32_t seed, unsigned steps) {
    std::mt19937 rng(seed);
    std::string tape;
    for (unsigned i = 0; i < steps; ++i) tape += alphabet[rng() % alphabet.size()];
    return tape;
}

// End with a single-operation deletion pass. Every trial reconstructs the
// fixture, and only a failure of the original property qualifies.
template<class Reproduces>
std::string minimize(std::string tape, Reproduces reproduces) {
    for (auto size = tape.size(); size; size /= 2) {
        std::size_t offset = 0;
        while (offset + size <= tape.size()) {
            auto trial = tape;
            trial.erase(offset, size);
            if (reproduces(trial)) {
                tape = std::move(trial);
                offset = 0;
            } else {
                offset += size;
            }
        }
    }
    return tape;
}

using Run = void (*)(const nuski::gfx::FontFace&, std::string_view);
void frames(const nuski::gfx::FontFace&, std::string_view);
void trace(const nuski::gfx::FontFace&, std::string_view);
std::string ndjson(std::string_view);
void overlays(const nuski::gfx::FontFace&, std::string_view);
void windows(const nuski::gfx::FontFace&, std::string_view);
void docking(const nuski::gfx::FontFace&, std::string_view);
void drag(const nuski::gfx::FontFace&, std::string_view);

} // namespace properties
