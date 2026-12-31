// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace workbench {
inline constexpr std::array scenes{"tiles", "bars", "dense"};
inline constexpr std::array ids{"nuski", "qt", "slint", "imgui", "tauri"};
inline constexpr std::array names{"Nuski", "Qt", "Slint", "Dear ImGui", "Tauri"};

inline constexpr std::array metalIds{"reference", "render", "combined", "imgui", "two"};
inline constexpr std::array metalNames{"Nuski SDF", "Nuski render", "Nuski combined", "Dear ImGui", "ImGui two"};
inline constexpr std::array d3dIds{"default", "blend", "general"};
inline constexpr std::array d3dNames{"Automatic", "Plain fills", "General shader"};
struct Measurements {
    std::vector<double> samples;
    std::array<double, 3> time{};
    std::vector<std::array<double, 3>> launches;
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

struct ContinuousLaunch {
    std::size_t id{}, rotation{}, delayMs{};
};

struct SampleLocation {
    std::size_t run{}, start{}, length{}, callback{};
};

struct Report {
    std::string system, cpu, compiler, utc, device;
    const std::string& hardware() const { return device.empty() ? cpu : device; }
    std::size_t rounds{};
    bool desktop{}, metal{}, d3d{};
    std::span<const char* const> labels() const {
        if (d3d) return d3dNames;
        return metal ? metalNames : names;
    }
    std::span<const char* const> keys() const {
        if (d3d) return d3dIds;
        return metal ? metalIds : ids;
    }
    bool milliseconds(std::size_t view) const { return desktop || (metal && view >= 2); }
    std::string size;
    double refreshHz{};
    std::vector<Row> rows;
    std::vector<ContinuousLaunch> continuous;
    bool hasProcessSamples() const { return desktop && continuous.empty(); }
    SampleLocation locate(std::size_t scene, std::size_t index) const;
};

Report loadReport(const std::filesystem::path& path);
std::string csv(const Report& report);
} // namespace workbench
