// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string_view>

// Each renderer owns its surface. Only the scene description and timing protocol are shared.
namespace probe {
constexpr int width = 960, height = 600;
constexpr int batch = 16, warmup = 5, samples = 25;
constexpr std::uint32_t clear = 0xff21170f; // little-endian RGBA

template<class Fill>
void scene(int count, int phase, Fill fill) {
    for (int i = 0; i < count; ++i) {
        const auto color = (i + phase) % 2 ? 0xffbaed40u : 0xffff855fu;
        if (count == 320) {
            const int h = 40 + (i * 37 + phase * 73) % 540;
            fill(i * 3, height - h, 2, h, color);
        } else {
            const int columns = count == 60 ? 10 : 40;
            const int w = width / columns, h = height / (count / columns);
            fill(i % columns * w + 2, i / columns * h + 2, w - 4, h - 4, color);
        }
    }
}

inline std::uint32_t digest(const unsigned char* pixels) {
    std::uint32_t hash = 2166136261u;
    for (int i = 0; i < width * height * 4; ++i) hash = (hash ^ pixels[i]) * 16777619u;
    return hash;
}

template<class Renderer>
void measure(Renderer& renderer, int count) {
    using Clock = std::chrono::steady_clock;
    auto first = digest(renderer.draw(count, 0));
    auto second = digest(renderer.draw(count, 1));
    std::cout << "{\"pixels\":[" << first << ',' << second << "],\"us\":[";
    for (int n = -warmup; n < samples; ++n) {
        auto start = Clock::now();
        for (int frame = 0; frame < batch; ++frame) renderer.draw(count, frame % 2);
        auto elapsed = std::chrono::duration<double, std::micro>(Clock::now() - start);
        if (n >= 0) std::cout << (n ? "," : "") << elapsed.count() / batch;
    }
    std::cout << "]}";
}

template<class Renderer>
int run(std::string_view version) {
    Renderer renderer;
    std::cout << "{\"version\":\"" << version << "\",\"tiles\":";
    measure(renderer, 60);
    std::cout << ",\"bars\":";
    measure(renderer, 320);
    std::cout << ",\"dense\":";
    measure(renderer, 960);
    std::cout << "}\n";
    return 0;
}
} // namespace probe
