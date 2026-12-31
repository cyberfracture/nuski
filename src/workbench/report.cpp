// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "report.h"

#include <nuski/core/json.h>
#include <algorithm>
#include <charconv>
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

std::array<double, 3> percentiles(std::span<const double> values) {
    std::vector<double> sorted(values.begin(), values.end());
    std::sort(sorted.begin(), sorted.end());
    const auto n = sorted.size();
    check(n > 0);
    return {(sorted[(n - 1) / 2] + sorted[n / 2]) / 2,
            sorted[(95 * n - 1) / 100], sorted[(99 * n - 1) / 100]};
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
    result.time = percentiles(result.samples);
    check(std::abs(result.time[0] - number(field(entry, "p50"))) < 1e-6);
    check(std::abs(result.time[1] - number(field(entry, "p95"))) < 1e-6);
    if (report.desktop) {
        const std::span<const double> intervals(result.samples);
        for (std::size_t i = 0; i < report.rounds; ++i)
            result.launches.push_back(percentiles(intervals.subspan(i * 120, 120)));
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

void frameProtocol(const Json& data, Report& report, int frames = 120, int warmups = 24) {
    check(field(data, "framesPerScene") == Json(frames));
    check(field(data, "warmupFrames") == Json(warmups));
    check(field(data, "logicalSize") == Json(Json::Array{960, 600}));

    const auto& size = as<Json::Array>(field(data, "size"));
    check(size.size() == 2);
    auto w = as<std::int64_t>(size[0]), h = as<std::int64_t>(size[1]);
    check(w > 0 && w <= 16384 && h > 0 && h <= 16384);
    check(std::abs(double(w) - 1.6 * double(h)) <= 2);
    report.size = std::to_string(w) + " × " + std::to_string(h);
}

void checkAdapter(const Json& entry, const Json& nuski) {
    const auto id = text(entry, "adapterId");
    std::uint64_t value{};
    const auto end = id.data() + id.size();
    const auto [pos, error] = std::from_chars(id.data(), end, value);
    check(error == std::errc{} && pos == end && value > 0);
    check(id == text(nuski, "adapterId") && text(entry, "device") == text(nuski, "device"));
}

void desktopHardware(const Json& data, Report& report) {
    const auto& rows = field(data, "rows");
    const auto& nuski = field(rows, "nuski");
    // Legacy v1 reports predate hardware identification. Never mix identified and unknown adapters.
    bool identified = as<Json::Object>(data).contains("gpuPreference");
    for (const auto& [name, row] : as<Json::Object>(rows)) {
        const auto& fields = as<Json::Object>(row);
        if (fields.contains("adapterId") || fields.contains("device")) identified = true;
    }
    if (!identified || text(nuski, "api") != "D3D12") return;
    for (const auto& [name, row] : as<Json::Object>(rows)) {
        const auto api = text(row, "api");
        if (api == "D3D11" || api == "D3D12") checkAdapter(row, nuski);
    }
    report.device = text(nuski, "device");
}

void desktopProtocol(const Json& data, Report& report) {
    frameProtocol(data, report);
    desktopHardware(data, report);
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

void addD3dFrame(Row& row, std::size_t scene, const Json& frame) {
    const auto& values = as<Json::Array>(frame);
    check(values.size() == 4);
    for (std::size_t view = 0; view < values.size(); ++view) {
        const auto us = number(values[view]);
        check(us >= 0 && us < 75e6);
        if (view == 0 || view == 3) check(us > 0);
        auto& destination = view == 0 ? row.data : row.extra[view - 1];
        destination[scene].samples.push_back(us);
    }
}

void parseD3d(const Json& data, Report& report) {
    frameProtocol(data, report);
    check(report.system == "Windows" && field(data, "instrumented") == Json(true));
    check(field(data, "columns") == Json(Json::Array{"gpuUs", "dxgiWaitUs", "presentUs", "intervalUs"}));
    const auto& frames = field(data, "frames");
    check(as<Json::Object>(frames).size() == d3dIds.size());
    const auto version = text(field(data, "host"), "nuskiVersion");
    report.device = text(data, "device");
    if (as<Json::Object>(data).contains("gpuPreference")) checkAdapter(data, data);
    for (std::size_t i = 0; i < d3dIds.size(); ++i) {
        const auto& series = field(frames, d3dIds[i]);
        check(as<Json::Object>(series).size() == scenes.size());
        Row row{i, {}, "Nuski " + version + "  ·  D3D12", {}, {}, {}};
        for (std::size_t j = 0; j < scenes.size(); ++j) {
            const auto& list = as<Json::Array>(field(series, scenes[j]));
            check(list.size() == report.rounds * 120);
            for (const auto& frame : list) addD3dFrame(row, j, frame);
        }
        report.rows.push_back(std::move(row));
    }
}

void finishTrace(Report& report) {
    for (auto& row : report.rows) {
        for (std::size_t j = 0; j < scenes.size(); ++j) {
            check(row.data[j].samples.size() == 120 * report.rounds);
            row.data[j].time = percentiles(row.data[j].samples);
            for (auto& group : row.extra) group[j].time = percentiles(group[j].samples);
        }
    }
}

// One launch has eight cycles of three 144-callback scenes. Only the very
// first callback has no predecessor. Keep every later interval, including
// scene changes and the phases normally used to warm up a short comparison.
constexpr std::size_t phases = 144, cycles = 8;
constexpr std::size_t callbacks = cycles * phases * scenes.size();

void addContinuousLaunch(const Json& item, Report& report, Row& row) {
    const auto rotation = as<std::int64_t>(field(item, "rotation"));
    const auto delay = as<std::int64_t>(field(item, "delayMs"));
    const auto id = as<std::int64_t>(field(item, "launch"));
    report.continuous.push_back({std::size_t(id), std::size_t(rotation), std::size_t(delay)});
    const auto& values = as<Json::Array>(field(item, "intervalsUs"));
    check(values.size() == callbacks - 1);
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto us = number(values[i]);
        check(us > 0 && us < 75e6);
        row.data[(std::size_t(rotation) + (i + 1) / phases) % scenes.size()].samples.push_back(us);
    }
    for (std::size_t j = 0; j < scenes.size(); ++j) {
        auto& sample = row.data[j];
        const auto count = cycles * phases - (j == std::size_t(rotation));
        sample.launches.push_back(percentiles(std::span(sample.samples).last(count)));
    }
}

void checkLaunch(const Json& item, std::size_t run, bool high) {
    // Mirror the rotated adapter, scene and delay order of benchmark_continuous.py.
    const auto turn = run / 6, order = run / 2 % 3, flip = run % 2;
    const auto id = 1 + 12 * turn + 4 * order + 2 * ((turn + high) % 2) + flip;
    check(as<std::int64_t>(field(item, "launch")) == std::int64_t(id));
    check(as<std::int64_t>(field(item, "rotation")) == std::int64_t((turn + order) % 3));
    check(as<std::int64_t>(field(item, "delayMs")) == std::int64_t(350 * ((turn + order + flip) % 2)));
}

void parseContinuous(const Json& data, Report& report) {
    frameProtocol(data, report, 144, 0);
    checkAdapter(data, data);
    check(field(data, "cycles") == Json(8) && field(data, "api") == Json("D3D12"));
    report.device = text(data, "device");
    report.refreshHz = number(field(data, "refreshHz"));
    check(report.refreshHz >= 1 && report.refreshHz <= 1000);
    const auto& launches = as<Json::Array>(field(data, "launches"));
    check(launches.size() == report.rounds && report.rounds == 18);
    const auto preference = text(data, "gpuPreference");
    check(preference == "high-performance" || preference == "minimum-power");
    Row row{0, text(data, "version"), "Nuski / D3D12  ·  8 cycles", {}, {}, {}};
    row.endpoint = "onFrame after GPU submission";
    for (const auto& launch : launches) {
        checkLaunch(launch, report.continuous.size(), preference == "high-performance");
        addContinuousLaunch(launch, report, row);
    }
    for (auto& series : row.data) series.time = percentiles(series.samples);
    report.rows.push_back(std::move(row));
    report.desktop = true;
}

Report reportHeader(const Json& data) {
    Report report;
    const auto schema = text(data, "schema");
    report.desktop = schema == "nuski.desktop.v1";
    report.metal = schema == "nuski.metal.v1";
    report.d3d = schema == "nuski.d3d12.v1";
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
    return report;
}

Report parseReport(const Json& data) {
    auto report = reportHeader(data);
    if (text(data, "schema") == "nuski.continuous.v1") {
        parseContinuous(data, report);
        return report;
    }
    if (report.metal || report.d3d) {
        if (report.metal) parseMetal(data, report);
        else parseD3d(data, report);
        finishTrace(report);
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

SampleLocation Report::locate(std::size_t scene, std::size_t index) const {
    if (continuous.empty()) return {index / 120, index / 120 * 120, 120, index % 120};
    std::size_t start = 0;
    for (std::size_t run = 0; run < continuous.size(); ++run) {
        const auto first = continuous[run].rotation;
        const auto count = cycles * phases - (scene == first);
        if (index < start + count) {
            const auto n = index - start + (scene == first);
            const auto slot = (scene + scenes.size() - first) % scenes.size();
            const auto callback = (n / phases * scenes.size() + slot) * phases + n % phases;
            return {run, start, count, callback};
        }
        start += count;
    }
    throw std::out_of_range("Sample outside continuous recording");
}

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

std::string traceCsv(const Report& report) {
    std::ostringstream out;
    out << "case,scene,frame,round,gpu_us,";
    out << (report.d3d ? "dxgi_wait_us,present_us,interval_us\n" : "host_us,drawable_wait_us,frame_age_us\n");
    out << std::setprecision(15);
    for (const auto& row : report.rows) {
        for (std::size_t j = 0; j < scenes.size(); ++j) {
            for (std::size_t i = 0; i < row.data[j].samples.size(); ++i) {
                out << report.keys()[row.id] << ',' << scenes[j] << ',' << i + 1 << ',' << i / 120 + 1;
                for (std::size_t view = 0; view < 4; ++view) out << ',' << row.samples(j, view).samples[i];
                out << '\n';
            }
        }
    }
    return out.str();
}

static std::string continuousCsv(const Report& report) {
    std::ostringstream out;
    out << "launch,delay_ms,callback,cycle,scene,phase,callback_us\n" << std::setprecision(15);
    std::array<std::size_t, 3> offsets{};
    for (const auto& launch : report.continuous) {
        for (std::size_t i = 1; i < callbacks; ++i) {
            const auto scene = (launch.rotation + i / phases) % scenes.size();
            const auto& data = report.rows.front().data[scene];
            out << launch.id << ',' << launch.delayMs << ',' << i + 1 << ',' << i / (3 * phases) + 1
                << ',' << scenes[scene] << ',' << i % phases << ',' << data.samples.at(offsets[scene]++) << '\n';
        }
    }
    return out.str();
}

static std::string comparisonCsv(const Report& report) {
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
std::string csv(const Report& report) {
    if (!report.continuous.empty()) return continuousCsv(report);
    if (report.metal || report.d3d) return traceCsv(report);
    return comparisonCsv(report);
}
} // namespace workbench
