// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "report.h"

#include <nuski/core/json.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace workbench {
namespace {
using Json = nuski::core::JsonValue;

void check(bool valid) {
    if (!valid) throw std::runtime_error("Invalid or incompatible benchmark report");
}

template<class T>
const T& as(const Json& value) {
    auto* p = value.getIf<T>();
    check(p != nullptr);
    return *p;
}

const Json& field(const Json& value, const char* key) {
    const auto& obj = as<Json::Object>(value);
    auto it = obj.find(key);
    check(it != obj.end());
    return it->second;
}

std::string text(const Json& obj, const char* key) {
    const auto& s = as<std::string>(field(obj, key));
    check(!s.empty() && s.size() < 256 && s.find_first_of("\r\n") == s.npos);
    return s;
}

double number(const Json& item) {
    if (const auto* i = item.getIf<std::int64_t>()) return double(*i);
    return as<double>(item);
}

void percentiles(Measurements& result) {
    auto sorted = result.samples;
    std::sort(sorted.begin(), sorted.end());
    const auto n = sorted.size();
    check(n > 0);
    result.time[0] = (sorted[(n - 1) / 2] + sorted[n / 2]) / 2;
    result.time[1] = sorted[(95 * n - 1) / 100];
    result.time[2] = sorted[(99 * n - 1) / 100];
}

Measurements measurements(const Json& entry, const Report& report) {
    Measurements result;
    const auto& samples = as<Json::Array>(field(entry, "us"));
    check(samples.size() == report.rounds * (report.desktop ? 120 : 25));
    for (const auto& item : samples) {
        double sample = number(item);
        check(sample > 0 && sample < (report.desktop ? 75e6 : 1e9));
        result.samples.push_back(sample);
    }
    percentiles(result);
    check(std::abs(result.time[0] - number(field(entry, "p50"))) < 1e-6);
    check(std::abs(result.time[1] - number(field(entry, "p95"))) < 1e-6);
    if (report.desktop) {
        check(std::abs(result.time[2] - number(field(entry, "p99"))) < 1e-6);
        check(std::abs(*std::max_element(result.samples.begin(), result.samples.end()) - number(field(entry, "maxUs"))) < 1e-6);
    }
    return result;
}

void validateProtocol(const Json& data) {
    check(text(data, "schema") == "nuski.offscreen.v1");
    check(field(data, "size") == Json(Json::Array{960, 600}));
    check(field(data, "framesPerBatch") == Json(16));
    check(field(data, "batchesPerRound") == Json(25));
    check(field(data, "warmupBatches") == Json(5));
    const auto& pixels = field(data, "pixels");
    check(field(pixels, "tiles") == Json(Json::Array{3736620485LL, 2427547077LL}));
    check(field(pixels, "bars") == Json(Json::Array{1397201637, 3149860197LL}));
    check(field(pixels, "dense") == Json(Json::Array{748260805, 2252090821LL}));
}

void desktopProtocol(const Json& data, Report& report) {
    check(field(data, "logicalSize") == Json(Json::Array{960, 600}));
    check(field(data, "framesPerScene") == Json(120));
    check(field(data, "warmupFrames") == Json(24));
    const auto& size = as<Json::Array>(field(data, "size"));
    check(size.size() == 2);
    auto w = as<std::int64_t>(size[0]), h = as<std::int64_t>(size[1]);
    check(w > 0 && w <= 16384 && h > 0 && h <= 16384);
    check(std::abs(double(w) - 1.6 * double(h)) <= 2);
    report.size = std::to_string(w) + " × " + std::to_string(h);
    const auto& rate = field(data, "refreshHz");
    if (rate != Json(nullptr)) {
        report.refreshHz = number(rate);
        check(report.refreshHz >= 1 && report.refreshHz <= 1000);
    }
}

ProcessSample processSample(const Json& sample) {
    ProcessSample result;
    result.firstMs = number(field(sample, "firstCallbackMs"));
    check(result.firstMs > 0 && result.firstMs < 75000);
    if (!as<Json::Object>(sample).contains("activeCpuMs")) return result;
    const auto active = number(field(sample, "activeCpuMs"));
    const auto wall = number(field(sample, "activeWallMs"));
    const auto rss = number(field(sample, "rssBytes"));
    const auto idle = number(field(sample, "idleCpuMs"));
    check(wall > 0 && wall < 75000 && active >= 0 && active < 1e10);
    check(rss >= 0 && rss < 1e16 && idle >= 0 && idle < 1e10);
    check(number(field(sample, "idleWallMs")) > 0);
    result.cpuPercent = 100 * active / wall;
    check(std::isfinite(result.cpuPercent));
    result.residentMiB = rss / (1024 * 1024);
    result.idleMs = idle;
    return result;
}

void describePacing(const Json& entry, Row& row) {
    if (!as<Json::Object>(entry).contains("requestedPacing")) return;
    const auto policy = text(entry, "requestedPacing");
    if (policy == "QSG_NO_VSYNC=1" || policy == "DXGI interval 0")
        row.backend += "  ·  interval 0";
    if (policy != "toolkit default" && policy != "requestAnimationFrame")
        row.endpoint += "  ·  " + policy;
}

void desktopRow(const Json& data, const Json& entry, Row& row, std::size_t rounds) {
    check(field(data, "size") == field(entry, "size"));
    row.endpoint = text(entry, "endpoint");
    describePacing(entry, row);
    const auto api = text(entry, "api");
    const std::array<std::string_view, 5> allowed{
        "|Metal|D3D12|Vulkan|", "|Metal|D3D11|D3D12|OpenGL|Vulkan|", "|OpenGL|", "|OpenGL|", "|Canvas2D|"};
    check(api.find('|') == api.npos && allowed[row.id].find("|" + api + "|") != std::string_view::npos);
    const auto& process = as<Json::Array>(field(entry, "process"));
    check(process.size() == rounds);
    for (const auto& sample : process) row.process.push_back(processSample(sample));
}

void addMetalFrame(Row& row, std::size_t scene, const Json& frame) {
    const auto& values = as<Json::Array>(frame);
    check(values.size() == 7);
    const double start = number(values[0]), wait = number(values[1]), submitted = number(values[2]);
    const double gpu = number(values[3]), shown = number(values[4]);
    if (shown <= 0) throw std::runtime_error("Incomplete Metal presentation. Inspect dropped or pending frames in the JSON.");
    check(start > 0 && wait >= 0 && submitted >= start + wait && shown >= submitted);
    check(shown - start < 75 && gpu > 0 && gpu < 75);
    row.data[scene].samples.push_back(gpu * 1e6);
    row.extra[0][scene].samples.push_back((submitted - start - wait) * 1e6);
    row.extra[1][scene].samples.push_back(wait * 1e6);
    row.extra[2][scene].samples.push_back((shown - start) * 1e6);
}

void addMetalLaunch(Row& row, const Json& launch, const Json& first) {
    check(field(launch, "device") == field(first, "device"));
    check(field(launch, "size") == field(first, "size"));
    const bool paired = row.id == 2 || row.id == 4;
    check(field(launch, "drawables") == Json(paired ? 2 : 3));
    if (!row.version.empty()) check(text(launch, "version") == row.version);
    row.version = text(launch, "version");
    const auto& frames = as<Json::Array>(field(launch, "frames"));
    check(frames.size() == 432);
    for (std::size_t i = 0; i < frames.size(); ++i)
        if (i % 144 >= 24) addMetalFrame(row, i / 144, frames[i]);
}

void parseMetal(const Json& data, Report& report) {
    check(field(data, "measured") == Json(120) && field(data, "warmup") == Json(24));
    check(field(data, "scenes") == Json(Json::Array{"tiles", "bars", "dense"}));
    check(field(data, "columns") == Json(Json::Array{
        "startS", "drawableWaitS", "beforeCommitS", "gpuS", "presentedS", "solids", "batches"}));
    const auto& launches = as<Json::Array>(field(data, "launches"));
    check(launches.size() == report.rounds * metalIds.size());
    const auto& size = as<Json::Array>(field(launches.front(), "size"));
    check(size.size() == 2);
    const auto w = as<std::int64_t>(size[0]), h = as<std::int64_t>(size[1]);
    check(w > 0 && h > 0 && w <= 16384 && h <= 16384);
    report.size = std::to_string(w) + " × " + std::to_string(h);
    constexpr std::array labels{"General shader · 3 drawables", "Optimized · 3 drawables",
        "Optimized · 2 drawables + pacing", "Metal · 3 drawables", "Metal · 2 drawables"};
    for (std::size_t i = 0; i < metalIds.size(); ++i)
        report.rows.push_back({i, {}, labels[i], {}, {}, {}});
    for (const auto& launch : launches) {
        const auto it = std::find(metalIds.begin(), metalIds.end(), text(launch, "case"));
        check(it != metalIds.end());
        addMetalLaunch(report.rows[std::size_t(it - metalIds.begin())], launch, launches.front());
    }
}

void finishMetal(Report& report) {
    for (auto& row : report.rows) {
        for (std::size_t j = 0; j < scenes.size(); ++j) {
            check(row.data[j].samples.size() == 120 * report.rounds);
            percentiles(row.data[j]);
            for (auto& group : row.extra) percentiles(group[j]);
        }
    }
}

Report parseReport(const Json& data) {
    Report report;
    report.desktop = text(data, "schema") == "nuski.desktop.v1";
    report.metal = text(data, "schema") == "nuski.metal.v1";
    auto rounds = as<std::int64_t>(field(data, "rounds"));
    check(rounds > 0 && rounds <= 20);
    report.rounds = std::size_t(rounds);
    const auto& host = field(data, "host");
    report.system = text(host, "system");
    if (report.system == "Darwin") report.system = "macOS";
    report.cpu = text(host, "cpu");
    report.compiler = text(host, "compiler");
    report.utc = text(data, "utc");
    check(report.utc.size() >= 19 && report.utc[10] == 'T');
    if (report.metal) {
        parseMetal(data, report);
        finishMetal(report);
        return report;
    }
    if (report.desktop) desktopProtocol(data, report);
    else validateProtocol(data);
    const auto& rows = as<Json::Object>(field(data, "rows"));
    check(rows.contains("nuski"));
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (!rows.contains(ids[i])) continue;
        const auto& entry = rows.at(ids[i]);
        Row row{i, text(entry, "version"), text(entry, "backend"), {}, {}, {}};
        if (report.desktop) desktopRow(data, entry, row, report.rounds);
        for (std::size_t j = 0; j < scenes.size(); ++j)
            row.data[j] = measurements(field(field(entry, "samples"), scenes[j]), report);
        report.rows.push_back(std::move(row));
    }
    check(report.rows.size() == rows.size());
    return report;
}
} // namespace

Report loadReport(const std::filesystem::path& path) {
    auto length = std::filesystem::file_size(path);
    check(length > 0 && length <= 12 * 1024 * 1024);
    std::ifstream input(path, std::ios::binary);
    std::string bytes(std::size_t(length), ' ');
    check(bool(input.read(bytes.data(), std::streamsize(length))));
    auto json = Json::parse(bytes, nuski::core::JsonParseOptions{true, 32});
    check(json.has_value());
    return parseReport(*json);
}

static void processColumns(std::ostream& out, const ProcessSample& sample) {
    out << ',' << sample.firstMs;
    if (sample.cpuPercent < 0) out << ",,,";
    else out << ',' << sample.cpuPercent << ',' << sample.residentMiB << ',' << sample.idleMs;
}

std::string metalCsv(const Report& report) {
    std::ostringstream out;
    out << "case,scene,frame,round,gpu_us,host_us,drawable_wait_us,frame_age_us\n" << std::setprecision(15);
    for (const auto& row : report.rows) {
        for (std::size_t j = 0; j < scenes.size(); ++j) {
            for (std::size_t i = 0; i < row.data[j].samples.size(); ++i) {
                out << metalIds[row.id] << ',' << scenes[j] << ',' << i + 1 << ',' << i / 120 + 1;
                for (std::size_t view = 0; view < 4; ++view) out << ',' << row.samples(j, view).samples[i];
                out << '\n';
            }
        }
    }
    return out.str();
}

std::string csv(const Report& report) {
    if (report.metal) return metalCsv(report);
    std::ostringstream out;
    if (report.desktop)
        out << "framework,scene,interval,callback_us,p50_us,p95_us,p99_us,round,first_callback_ms,root_cpu_percent,root_rss_mib,root_idle_cpu_ms\n";
    else
        out << "framework,scene,batch,us_per_frame,p50_us,p95_us\n";
    out << std::setprecision(15);
    for (const auto& row : report.rows) {
        for (std::size_t j = 0; j < scenes.size(); ++j) {
            const auto& data = row.data[j];
            for (std::size_t i = 0; i < data.samples.size(); ++i) {
                out << names[row.id] << ',' << scenes[j] << ',' << i + 1 << ',' << data.samples[i]
                    << ',' << data.time[0] << ',' << data.time[1];
                if (report.desktop) {
                    out << ',' << data.time[2] << ',' << i / 120 + 1;
                    processColumns(out, row.process[i / 120]);
                }
                out << '\n';
            }
        }
    }
    return out.str();
}
} // namespace workbench
