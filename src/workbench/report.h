// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace workbench {
inline constexpr std::array scenes{"tiles", "bars", "dense"};
inline constexpr std::array ids{"nuski", "qt", "slint", "imgui", "tauri"};
inline constexpr std::array names{"Nuski", "Qt", "Slint", "Dear ImGui", "Tauri"};

inline constexpr std::array metalIds{"reference", "render", "combined", "imgui", "two"};
inline constexpr std::array metalNames{"Nuski SDF", "Nuski render", "Nuski combined", "Dear ImGui", "ImGui two"};
struct Measurements {
    std::vector<double> samples;
    std::array<double, 3> time{};
};

struct ProcessSample {
    double firstMs{};
    double cpuPercent{-1}, residentMiB{-1}, idleMs{-1};
};

struct Row {
    std::size_t id{};
    std::string version;
    std::string backend;
    std::array<Measurements, 3> data;
    std::string endpoint;
    std::vector<ProcessSample> process;
    std::array<std::array<Measurements, 3>, 3> extra{};
    const Measurements& samples(std::size_t scene, std::size_t view) const {
        return view == 0 ? data[scene] : extra[view - 1][scene];
    }
};

struct Report {
    std::string system, cpu, compiler, utc;
    std::size_t rounds{};
    bool desktop{}, metal{};
    auto& labels() const { return metal ? metalNames : names; }
    auto& keys() const { return metal ? metalIds : ids; }
    bool milliseconds(std::size_t view) const { return desktop || (metal && view >= 2); }
    std::string size;
    double refreshHz{};
    std::vector<Row> rows;
};

Report loadReport(const std::filesystem::path& path);
std::string csv(const Report& report);
} // namespace workbench
