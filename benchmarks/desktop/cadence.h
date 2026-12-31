// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "../probe.h"
#include <array>
#include <iomanip>
#include <string>

namespace desktop {
// Interval i includes the work that advanced the visible scene to state i.
// Reset the baseline on every scene change. No readbacks in the timed path.
using Clock = std::chrono::steady_clock;
constexpr int warm = 24, measured = 120, total = warm + measured;
constexpr std::array counts{60, 320, 960};
constexpr std::array keys{"tiles", "bars", "dense"};

struct Cadence {
    int frame{};
    Clock::time_point previous{};
    std::array<std::array<double, measured>, 3> samples{};
    std::uint64_t adapterId{};
    std::string device;

    bool done() const { return frame == 3 * total; }

    template<class Fill>
    void draw(Fill fill) const {
        if (done()) return;
        const int index = frame / total, phase = frame % total;
        probe::scene(counts[index], phase, [&](int x, int y, int w, int h, std::uint32_t color) {
            if (index == 2) y = (y + probe::height - phase * 3) % probe::height;
            fill(x, y, w, h, color);
        });
    }

    void tick() {
        const auto now = Clock::now();
        if (!frame) std::cout << "first" << std::endl;
        const auto index = frame / total, phase = frame % total;
        if (phase >= warm)
            samples[index][phase - warm] = std::chrono::duration<double, std::micro>(now - previous).count();
        previous = now;
        ++frame;
        if (done()) std::cout << "idle" << std::endl;
    }

    void report(std::string_view version, std::string_view backend, int width, int height) const {
        std::cout << std::setprecision(12) << R"({"version":")" << version << R"(","backend":")"
                  << backend << R"(","size":[)" << width << ',' << height
                  << R"(],"frames":)" << frame << R"(,"scenes":{)";
        for (std::size_t i = 0; i < samples.size(); ++i) {
            std::cout << (i ? ",\"" : "\"") << keys[i] << "\":[";
            for (std::size_t j = 0; j < measured; ++j)
                std::cout << (j ? "," : "") << samples[i][j];
            std::cout << ']';
        }
        std::cout << '}';
        if (adapterId) {
            std::cout << ",\"adapterId\":\"" << adapterId << "\",\"device\":" << std::quoted(device);
        }
        std::cout << '}' << std::endl;
    }
};
} // namespace desktop
