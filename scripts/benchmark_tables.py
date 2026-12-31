#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Regenerate only the measured tables in the README from published JSON."""
import argparse
import json
import math
import statistics
from pathlib import Path

import benchmark
import benchmark_continuous as continuous
import benchmark_d3d12 as d3d
import benchmark_desktop as desktop
import benchmark_metal as metal

ROOT = Path(__file__).resolve().parents[1]
HOSTS = {"linux-x64": "Linux", "macos-arm64": "macOS", "windows-x64": "Windows"}
LABELS = dict(zip(benchmark.NAMES, ("Nuski", "Qt", "Slint", "Dear ImGui", "Tauri")))
INTERNAL = [
    ("1080p software redraw, 8 workers", "sw_present_1080p", "mt_full_p50_us"),
    ("1080p incremental hover update, 8 workers", "sw_present_1080p", "mt_inc_p50_us"),
    ("Warm 1,000-widget frame", "widget_tree_1k_build", "p50_us"),
    ("Change one label in that tree", "widget_tree_1k_mutation", "p50_us"),
    ("Scroll a 100,000-item list", "virtual_list_100k_scroll", "p50_us"),
    ("Scroll a 100,000-row table", "table_view_100k_scroll", "p50_us"),
    ("100,000-point chart, M4 and LTTB reductions", "canvas_chart_100k_m4", "p50_us"),
    ("Audit 500 labels", "audit_500_labels", "p50_us"),
]


def reports():
    result = {}
    for stem in HOSTS:
        file = ROOT / "benchmarks/results" / (stem + ".json")
        if file.is_file():
            result[stem] = json.loads(file.read_bytes())
    if not result or len({data["sourceSha256"] for data in result.values()}) != 1:
        raise ValueError("Publish a set of reports from the same source")
    return result


def row(*cells):
    return "| " + " | ".join(cells) + " |"


def validate(data):
    protocol = (data["schema"], data["size"], data["rounds"], data["warmupBatches"],
                data["framesPerBatch"], data["batchesPerRound"], data["pixels"])
    if protocol != (benchmark.SCHEMA, [960, 600], 5, 5, 16, 25, benchmark.PIXELS):
        raise ValueError("Unexpected comparison protocol")
    present = data["internal"]["sw_present_1080p"]
    if present["mt_threads"] != 8 or present["digestMatch"] != 1:
        raise ValueError("Unexpected presenter configuration or mismatched pixels")
    if not data["verifiedBuild"] or data["host"]["nuskiLto"] != "ON" or data["order"] != list(data["rows"]):
        raise ValueError("Check the build and launch order")


def cell(values):
    if any(type(x) not in (float, int) or not 0 < x < 1e9 for x in values["us"]):
        raise ValueError("Invalid offscreen frame time")
    if len(values["us"]) != 125 or benchmark.summarize(values["us"]) != values:
        raise ValueError("Unverified samples or stale percentiles")
    return f'{values["p50"]:,.1f} / {values["p95"]:,.1f}'


def host_rows(stem, data):
    host = data["host"]
    link = f"[{HOSTS[stem]}](benchmarks/results/{stem}.json)"
    webview = data["rows"].get("tauri", {}).get("webview", "")
    info = f'{host["cpu"]} · {host["arch"]} · {host["compiler"]}'
    if webview:
        info += f" · WebView {webview}"
    yield f'**{link}** {host["osVersion"]} · {info} · {data["utc"][:10]} UTC'
    yield ""
    yield row("Framework", "60 tiles", "320 bars", "960 tiles")
    yield row("---", "---:", "---:", "---:")
    for key, name in LABELS.items():
        if key in data["rows"]:
            series = data["rows"][key]
            values = [cell(series["samples"][k]) for k in benchmark.PIXELS]
            yield row(name + " " + series["version"], *values)
        else:
            yield row(name, "Unavailable", "Unavailable", "Unavailable")
    yield ""


def verify_desktop(data, offscreen):
    protocol = (data["schema"], data["logicalSize"], data["warmupFrames"], data["framesPerScene"],
                data["rounds"], data["verifiedBuild"], data["order"])
    if protocol != (desktop.SCHEMA, [960, 600], 24, 120, 5, True, list(benchmark.NAMES)):
        raise ValueError("Expected five complete desktop rounds")
    desktop.validate_size(data["size"])
    if data["host"] != offscreen["host"] or data["sourceSha256"] != offscreen["sourceSha256"]:
        raise ValueError("Desktop and offscreen reports must use the same source and machine")
    if list(data["rows"]) != data["order"] or not 1 <= data["refreshHz"] <= 1000:
        raise ValueError("Unexpected desktop order or missing display rate")
    if "gpuPreference" in data and data["rows"]["qt"]["api"] in ("D3D11", "D3D12"):
        verify_adapter(data)
    for key, values in data["rows"].items():
        verify_identity(key, values, offscreen["rows"][key])
        verify_probe(key, values, data)


def verify_identity(key, values, reference):
    if values["webview"] != reference["webview"]:
        raise ValueError("WebView version mismatch")
    if len(bytes.fromhex(reference["binarySha256"])) != 32:
        raise ValueError("Missing offscreen executable fingerprint")
    if key in {"tauri", "slint"} and values["binarySha256"] != reference["binarySha256"]:
        raise ValueError("Expected shared Rust executable")
    if values["version"] != reference["version"]:
        raise ValueError("Desktop and offscreen version mismatch")


def verify_pacing(key, values):
    if values["requestedPacing"] == "QSG_NO_VSYNC=1" and key == "qt":
        return
    expected = "toolkit default" if key == "qt" else desktop.requested_pacing(key, values["api"])
    if values["requestedPacing"] != expected:
        raise ValueError("Unexpected presentation policy")


def verify_probe(key, values, data):
    verify_pacing(key, values)
    if values["endpoint"] != desktop.ENDPOINTS[key] or values["api"] not in desktop.APIS[key]:
        raise ValueError("Unexpected callback or graphics API")
    if values["size"] != data["size"] or not values["version"]:
        raise ValueError("Frame size or version mismatch")
    if len(bytes.fromhex(values["binarySha256"])) != 32 or len(values["process"]) != data["rounds"]:
        raise ValueError("Missing executable fingerprint or round")
    if any(not 0 < p["firstCallbackMs"] < 75000 for p in values["process"]):
        raise ValueError("Invalid first callback")
    for scene in desktop.KEYS:
        entry = values["samples"][scene]
        verify_series(entry, data["refreshHz"], data["rounds"])


def verify_series(entry, hz, rounds=5):
    samples = entry["us"]
    if len(samples) != rounds * desktop.COUNT or any(type(x) not in (float, int) or not 0 < x < 75e6 for x in samples):
        raise ValueError("Incomplete desktop intervals")
    if desktop.summarize(samples, hz) != entry:
        raise ValueError("Stale desktop summary")


def desktop_row(key, values):
    samples = values["samples"]
    latency = statistics.median(p["firstCallbackMs"] for p in values["process"])
    peak_ms = max(samples[k]["maxUs"] for k in desktop.KEYS) / 1000
    gaps = sum(samples[k]["longIntervals"] for k in desktop.KEYS)
    times = [" / ".join(f'{samples[k][p] / 1000:.2f}' for p in ("p50", "p95", "p99"))
             for k in desktop.KEYS]
    return row(LABELS[key] + " " + values["version"], values["api"], *times,
               f"{peak_ms:.2f}", str(gaps), f"{latency:.1f}")


def verify_windows_protocol(data):
    protocol = (data["schema"], data["logicalSize"], data["warmupFrames"], data["framesPerScene"],
                data["rounds"], data["verifiedBuild"], data["order"], list(data["rows"]))
    if protocol != (desktop.SCHEMA, [960, 600], 24, 120, 6, True, ["nuski", "qt"], ["nuski", "qt"]):
        raise ValueError("Expected six alternating Nuski and Qt rounds")
    desktop.validate_size(data["size"])
    if data["host"]["system"] != "Windows" or not 1 <= data["refreshHz"] <= 1000:
        raise ValueError("Expected Windows display metadata")
    if len(bytes.fromhex(data["sourceSha256"])) != 32 or data["host"]["nuskiLto"] != "ON":
        raise ValueError("Expected a source fingerprint and LTO")


def verify_windows_pair(data, api):
    verify_windows_protocol(data)
    for key, expected in (("nuski", "D3D12"), ("qt", api)):
        values = data["rows"][key]
        if values["api"] != expected:
            raise ValueError("Unexpected graphics API or framework version")
        if key == "qt" and values["requestedPacing"] != "QSG_NO_VSYNC=1":
            raise ValueError("Expected the Qt interval override")
        verify_probe(key, values, data)
    verify_adapter(data)


def verify_adapter(data):
    if desktop.direct3d_device(data["rows"]["nuski"]) != desktop.direct3d_device(data["rows"]["qt"]):
        raise ValueError("Nuski and Qt must use the same adapter")


def windows_identity(data):
    probes = [(v["version"], v["binarySha256"]) for v in data["rows"].values()]
    return data["host"], data["size"], data["refreshHz"], data["sourceSha256"], probes


def launch_stats(row, scene):
    samples = row["samples"][scene]["us"]
    return [desktop.summarize(samples[i:i + desktop.COUNT], None) for i in range(0, len(samples), desktop.COUNT)]


def windows_summary(data):
    nuski, qt = [data["rows"][key] for key in ("nuski", "qt")]
    pairs = [(a, b) for scene in desktop.KEYS
             for a, b in zip(launch_stats(nuski, scene), launch_stats(qt, scene), strict=True)]
    changes = [100 * (1 - nuski["samples"][key]["p50"] / qt["samples"][key]["p50"]) for key in desktop.KEYS]
    if min(changes) > 0:
        comparison = f"**{min(changes):.1f}–{max(changes):.1f}% shorter**"
    else:
        comparison = f"**{100 - max(changes):.1f}–{100 - min(changes):.1f}% of Qt’s**"
    wins, tails, peaks = (sum(a[k] < b[k] for a, b in pairs) for k in ("p50", "p99", "maxUs"))
    return (f"Against **Qt {qt['api']}**, Nuski’s median callback intervals were {comparison} across the three "
            f"scenes. Nuski had the lower median in {wins} of {len(pairs)} paired scene runs, "
            f"the lower P99 in {tails} of {len(pairs)} and the lower maximum in {peaks} of {len(pairs)}.")


def windows_tails(reports):
    labels = ("tiles", "bars", "scrolling")
    comparisons = []
    for report in reports:
        a, b = [report["rows"][key] for key in ("nuski", "qt")]
        for key, label in zip(desktop.KEYS, labels, strict=True):
            comparisons.append((a["samples"][key], b["samples"][key], label + " on " + b["api"]))
    counts = [sum(a[p] < b[p] for a, b, _ in comparisons) for p in ("p95", "p99")]
    exceptions = [label for a, b, label in comparisons if b["p99"] < a["p99"]]
    result = (f"Nuski recorded the shorter P95 interval in {counts[0]} of 6 comparisons "
              f"and the shorter P99 in {counts[1]} of 6.")
    if exceptions:
        items = ", ".join(exceptions[:-1]) + " and " + exceptions[-1] if len(exceptions) > 1 else exceptions[0]
        result += " Qt had a lower P99 for " + items + "."
    return result


def verify_windows_support(pair, stable, trace):
    for key in ("host", "logicalSize", "size", "warmupFrames", "framesPerScene"):
        if pair[key] != stable[key] or pair[key] != trace[key]:
            raise ValueError("Inconsistent Windows trace or stability metadata")
    if pair["sourceSha256"] != stable["sourceSha256"] or pair["sourceSha256"] != trace["baseSourceSha256"]:
        raise ValueError("Use the same source revision for the Windows reports")
    settings = (stable["schema"], stable["rounds"], stable["order"], list(stable["rows"]),
                stable["verifiedBuild"], stable["refreshHz"])
    if settings != (desktop.SCHEMA, 20, ["nuski"], ["nuski"], True, pair["refreshHz"]):
        raise ValueError("Expected a verified 20-launch stability run")
    probe = stable["rows"]["nuski"]
    verify_probe("nuski", probe, stable)
    if probe["binarySha256"] != pair["rows"]["nuski"]["binarySha256"] or probe["api"] != "D3D12":
        raise ValueError("Stability run must use the paired D3D12 executable")
    verify_windows_hardware(pair, stable, trace)
    verify_windows_trace(trace, probe["binarySha256"])


def verify_windows_hardware(pair, stable, trace):
    hardware = desktop.direct3d_device(pair["rows"]["nuski"])
    for support, device in ((stable, stable["rows"]["nuski"]), (trace, trace)):
        if support["gpuPreference"] != pair["gpuPreference"] or desktop.direct3d_device(device) != hardware:
            raise ValueError("Trace, stability and comparison must use the same adapter")


def verify_windows_trace(trace, ordinary_binary):
    if trace["schema"] != "nuski.d3d12.v1" or not trace["instrumented"] or trace["rounds"] != 3:
        raise ValueError("Expected a separate three-round D3D12 trace")
    if len(bytes.fromhex(trace["binarySha256"])) != 32 or trace["binarySha256"] == ordinary_binary:
        raise ValueError("Use a separate executable for the instrumented trace")
    if not trace["device"] or tuple(trace["columns"]) != d3d.COLUMNS or set(trace["frames"]) != set(d3d.MODES):
        raise ValueError("Unexpected D3D12 trace layout")
    for scenes in trace["frames"].values():
        verify_trace_scenes(scenes, trace["rounds"] * desktop.COUNT)


def verify_trace_scenes(scenes, expected):
    if set(scenes) != set(desktop.KEYS):
        raise ValueError("Missing D3D12 scene")
    for frames in scenes.values():
        verify_trace_frames(frames, expected)


def verify_trace_frames(frames, expected):
    if len(frames) != expected:
        raise ValueError("Incomplete D3D12 trace")
    for frame in frames:
        if len(frame) != len(d3d.COLUMNS) or not all(type(x) in (int, float) and 0 <= x < 75e6 for x in frame):
            raise ValueError("Invalid D3D12 timing")
        if not frame[0] or not frame[3]:
            raise ValueError("Missing GPU draw or callback interval")


def stability_summary(pair, stem):
    folder = ROOT / "benchmarks/results/d3d12"
    stable = json.loads((folder / f"{stem}-stability.json").read_bytes())
    trace = json.loads((folder / f"{stem}-gpu.json").read_bytes())
    verify_windows_support(pair, stable, trace)
    series = stable["rows"]["nuski"]["samples"]
    samples = [us for key in desktop.KEYS for us in series[key]["us"]]
    period = 1e6 / stable["refreshHz"]
    over = sum(us > period for us in samples)
    return (f"In the [20-launch stability run](benchmarks/results/d3d12/{stem}-stability.json), "
            f"{over:,} of {len(samples):,} measured callback intervals exceeded one refresh period "
            f"({period / 1000:.2f} ms). The longest interval was {max(samples) / 1000:.2f} ms.")


def windows_pairs(stem, preference):
    pairs = []
    for api in ("D3D12", "D3D11"):
        file = ROOT / "benchmarks/results/desktop" / f"{stem}-qt-{api.lower()}.json"
        data = json.loads(file.read_bytes())
        verify_windows_pair(data, api)
        if data["gpuPreference"] != preference:
            raise ValueError("Wrong Windows GPU preference")
        if pairs and windows_identity(pairs[0]) != windows_identity(data):
            raise ValueError("Use the same Windows machine and binaries for both Qt backends")
        if pairs and desktop.direct3d_device(pairs[0]["rows"]["nuski"]) != desktop.direct3d_device(data["rows"]["nuski"]):
            raise ValueError("Qt backends must use the same adapter")
        pairs.append(data)
    return pairs


def windows_pair_rows(pairs, stem):
    yield row("Qt backend", "Framework", "API", "60 tiles", "320 bars", "960 scrolling tiles",
              "Max (ms)", "Long gaps", "First (ms)")
    yield row("---", "---", "---", "---:", "---:", "---:", "---:", "---:", "---:")
    for data in pairs:
        api = data["rows"]["qt"]["api"]
        link = f"[{api}](benchmarks/results/desktop/{stem}-qt-{api.lower()}.json)"
        for key, values in data["rows"].items():
            yield f"| {link} " + desktop_row(key, values)


def windows_section(pairs, stem):
    first = pairs[0]
    width, height = first["size"]
    yield f'#### {first["rows"]["nuski"]["device"]}'
    yield ""
    yield (f'Windows {first["host"]["osVersion"]} · {first["host"]["cpu"]} · '
           f'{width} × {height} physical px · {first["refreshHz"]:g} Hz · {first["utc"][:10]} UTC')
    yield ""
    yield from windows_pair_rows(pairs, stem)
    yield ""
    for data in pairs:
        yield "- " + windows_summary(data)
    yield ""
    yield windows_tails(pairs)
    yield ""
    yield stability_summary(first, stem)


def windows_controls(discrete):
    controls = windows_pairs("basic-windows-rtx", "high-performance")
    if (windows_identity(discrete[0]) != windows_identity(controls[0]) or
            desktop.direct3d_device(discrete[0]["rows"]["nuski"]) !=
            desktop.direct3d_device(controls[0]["rows"]["nuski"])):
        raise ValueError("Use the same RTX adapter, machine and binaries for the Qt render loop controls")
    yield "#### RTX 3060 with the Qt basic render loop"
    yield ""
    yield ("The default Qt loop produced several gaps near half a second on this laptop. "
           "These separate pairs requested `QSG_RENDER_LOOP=basic` with the same adapter, "
           "binaries and interval settings. All gaps remain in the samples. "
           "[Reproduce the control runs](docs/benchmarks.md#qt-render-loop-check).")
    yield ""
    yield from windows_pair_rows(controls, "basic-windows-rtx")
    yield ""
    yield windows_tails(controls)


def process_metrics(sample):
    cpu, wall, rss = (sample.get(key) for key in ("activeCpuMs", "activeWallMs", "rssBytes"))
    if not all(type(v) in (int, float) and math.isfinite(v) for v in (cpu, wall, rss)):
        raise ValueError("Missing process counters")
    if cpu < 0 or wall <= 0 or rss <= 0:
        raise ValueError("Invalid process counters")
    return cpu, wall, 100 * cpu / wall, rss / 2**20


def process_row(device, framework, samples):
    # Match the workbench. Long stalls can skew the ratio of pooled totals.
    columns = zip(*(process_metrics(p) for p in samples), strict=True)
    return row(device, LABELS[framework], *(f"{statistics.median(c):.1f}" for c in columns))


def windows_resources(integrated, discrete):
    yield "#### Process costs in the primary D3D12 pairs"
    yield ""
    yield ("Both programs performed the same number of callbacks. Each column shows the median "
           "across six launches. CPU % measures the share of one logical core during each active "
           "interval. A long wait lowers this percentage. CPU time shows how much processor time "
           "the main process used. The working set is sampled at the end of animation.")
    yield ""
    yield row("GPU", "Framework", "CPU time (ms)", "Elapsed (ms)", "CPU %", "Working set (MiB)")
    yield row("---", "---", "---:", "---:", "---:", "---:")
    for report in (integrated, discrete):
        for key, probe in report["rows"].items():
            yield process_row(probe["device"], key, probe["process"])


def continuous_report(pair, stem):
    file = f"benchmarks/results/d3d12/{stem}-continuous.json"
    data = json.loads((ROOT / file).read_bytes())
    continuous.verify(data)
    for field in ("host", "logicalSize", "size", "refreshHz", "gpuPreference"):
        if pair[field] != data[field]:
            raise ValueError(f"Continuous run has a different {field}")
    probe = pair["rows"]["nuski"]
    if pair["sourceSha256"] != data["baseSourceSha256"] or data["binarySha256"] == probe["binarySha256"]:
        raise ValueError("Expected the continuous probe on the paired source revision")
    if desktop.direct3d_device(data) != desktop.direct3d_device(probe):
        raise ValueError("Continuous run used a different adapter")
    return file, data


def continuous_table(integrated, discrete):
    yield "#### Sustained rendering"
    yield ""
    yield ("Each Nuski window ran eight cycles of all three scenes. These intervals include the "
           "initial frames and scene changes. **Total** sums the time between the first and last "
           "callback of each launch. The last column counts launches with at least one "
           "interval over 400 ms. Choose **All reports → Sustained** in NuskiBench to "
           "[inspect and reproduce the spikes](docs/benchmarks.md#sustained-windows-runs).")
    yield ""
    yield row("GPU", "Intervals", "Total (s)", "Median (ms)", "P99 (ms)", "Max (ms)", "Over one period",
              "Over 400 ms", "Launches affected")
    yield row("---", "---:", "---:", "---:", "---:", "---:", "---:", "---:", "---:")
    binary = None
    for pair, stem in ((integrated, "windows"), (discrete, "windows-rtx")):
        file, data = continuous_report(pair, stem)
        if binary and binary != data["binarySha256"]:
            raise ValueError("Expected one continuous executable across both GPUs")
        binary = data["binarySha256"]
        yield continuous_row(file, data)


def continuous_row(file, data):
    runs = [entry["intervalsUs"] for entry in data["launches"]]
    intervals = [us for launch in runs for us in launch]
    stats = desktop.summarize(intervals, data["refreshHz"])
    times = [f"{stats[key] / 1000:.3f}" for key in ("p50", "p99", "maxUs")]
    return row(f'[{data["device"]}]({file})', f"{len(intervals):,}", f"{sum(intervals) / 1e6:.2f}", *times,
               str(sum(us > 1e6 / data["refreshHz"] for us in intervals)),
               str(sum(us > 400000 for us in intervals)),
               f"{sum(max(run) > 400000 for run in runs)} of {len(runs)}")


def windows_tables():
    integrated = windows_pairs("windows", "minimum-power")
    discrete = windows_pairs("windows-rtx", "high-performance")
    if windows_identity(integrated[0]) != windows_identity(discrete[0]):
        raise ValueError("Expected the same Windows machine and executables across adapters")
    if integrated[0]["rows"]["nuski"]["adapterId"] == discrete[0]["rows"]["nuski"]["adapterId"]:
        raise ValueError("The Windows reference set requires two distinct physical adapters")
    yield from windows_section(integrated, "windows")
    yield ""
    yield from windows_section(discrete, "windows-rtx")
    yield ""
    yield from windows_resources(integrated[0], discrete[0])
    yield ""
    yield from windows_controls(discrete)
    yield ""
    yield from continuous_table(integrated[0], discrete[0])


def desktop_tables():
    for stem, reference in reports().items():
        file = ROOT / "benchmarks/results/desktop" / (stem + ".json")
        data = json.loads(file.read_bytes())
        verify_desktop(data, reference)
        width, height = data["size"]
        host = data["host"]
        link = f"[{HOSTS[stem]}](benchmarks/results/desktop/{stem}.json)"
        yield (f'**{link}** {host["osVersion"]} · {host["cpu"]} · {width} × {height} physical px · '
               f'{data["refreshHz"]:g} Hz · {data["utc"][:10]} UTC')
        yield ""
        yield row("Framework", "API", "60 tiles", "320 bars", "960 scrolling tiles", "Max (ms)", "Long gaps", "First (ms)")
        yield row("---", "---", "---:", "---:", "---:", "---:", "---:", "---:")
        for key, values in data["rows"].items():
            yield desktop_row(key, values)
        yield ""
        if data["rows"]["qt"]["requestedPacing"] == "QSG_NO_VSYNC=1":
            yield ("Qt Quick used `QSG_NO_VSYNC=1` after its default configuration timed out twice. "
                   "Nuski used DXGI interval zero. See [Windows reproduction](docs/benchmarks.md#run-a-comparison).")
            yield ""


def verify_launch(launch, expected, hashes):
    case = launch["case"]
    if case != expected or launch["drawables"] != (2 if case in ("combined", "two") else 3):
        raise ValueError("Unexpected Metal case order or buffering")
    if hashes[case] != hashes["imgui" if case in metal.PEERS else "reference"]:
        raise ValueError("Expected one binary per toolkit")
    if len(launch["frames"]) != metal.TOTAL * len(metal.SCENES):
        raise ValueError("Incomplete Metal launch")
    first = launch["startup"]
    if metal.startup("STARTUP {submitted} {presented} {dropped}".format(**first)) != first:
        raise ValueError("Invalid startup counters")
    metal.check_path(case, launch["frames"])
    for i, frame in enumerate(launch["frames"]):
        if metal.decode_frame(f"FRAME {i} " + " ".join(map(str, frame)), i) != frame:
            raise ValueError("Invalid Metal sample")


def verify_metal(data):
    protocol = (data["schema"], data["rounds"], data["warmup"], data["measured"],
                tuple(data["columns"]), tuple(data["scenes"]), len(data["launches"]))
    if protocol != ("nuski.metal.v1", 5, metal.WARM, metal.MEASURED, metal.COLUMNS, metal.SCENES, 25):
        raise ValueError("Expected five complete Metal rounds")
    for digest in [data["sourceSha256"], *data["binarySha256"].values()]:
        if len(bytes.fromhex(digest)) != 32:
            raise ValueError("Missing Metal fingerprint")
    for i, launch in enumerate(data["launches"]):
        verify_launch(launch, metal.CASES[(i // 5 + i) % 5], data["binarySha256"])
    summary = metal.aggregate(data["launches"], data["rounds"])
    if summary != data["summary"]:
        raise ValueError("Stale Metal summary")
    if any(r["presented"] != 600 for scenes in summary.values() for r in scenes.values()):
        raise ValueError("Incomplete Metal presentations")


def gpu_comparison(data, case, peer):
    def median(samples, scene):
        return samples[scene]["gpuUs"]["p50"]

    local, other = (data["summary"][k] for k in (case, peer))
    changes = [100 * (median(local, s) / median(other, s) - 1) for s in metal.SCENES]
    if all(x < 0 for x in changes):
        return "{:.1f}%, {:.1f}% and {:.1f}% less".format(*map(abs, changes))
    return "{:+.1f}%, {:+.1f}% and {:+.1f}%".format(*changes)


def median_and_tail(values):
    return f'{values["p50"]:.2f} / {values["p99"]:.2f}'


def metal_tables():
    path = "benchmarks/results/metal/macos-arm64.json"
    data = json.loads((ROOT / path).read_bytes())
    verify_metal(data)
    first = data["launches"][0]
    w, h = first["size"]
    version = data["launches"][1]["version"]
    yield (f'With **three drawables and no adaptive pacing**, Nuski used **{gpu_comparison(data, "render", "imgui")} '
           f'median GPU time** relative to Dear ImGui {version} for tiles, bars and scrolling. '
           f'With **two drawables** and Nuski pacing enabled, Nuski used **{gpu_comparison(data, "combined", "two")} '
           'median GPU time** relative to two-drawable ImGui.')
    yield ""
    yield (f'**[Raw frames]({path})** macOS {data["host"]["osVersion"]} · {first["device"]} · '
           f'{w} × {h} physical px · {data["utc"][:10]} UTC')
    yield ""
    yield row("Metal configuration", "60 tiles", "320 bars", "960 scrolling tiles",
              "Host (µs)", "Drawable wait (ms)", "Age P50 / P99 (ms)", "Shown (Hz)")
    yield row("---", *(["---:"] * 7))
    labels = {"reference": "Nuski general · 3", "render": "Nuski optimized · 3", "imgui": "Dear ImGui · 3",
              "combined": "Nuski optimized + pacing · 2", "two": "Dear ImGui · 2"}
    for key, label in labels.items():
        samples = data["summary"][key]
        gpu = [median_and_tail(samples[name]["gpuUs"]) for name in metal.SCENES]
        dense = samples["dense"]
        hz = f'{dense["hz"]:.2f}' if dense["hz"] else "n/a"
        yield row(label, *gpu, median_and_tail(dense["hostUs"]), f'{dense["waitMs"]["p50"]:.2f}',
                  median_and_tail(dense["ageMs"]), hz)


def baseline_rows(published):
    yield "#### What changed in the software renderer"
    yield ""
    yield ("For one- and two-pixel spans Nuski now stores the pixels directly. A single-threaded full redraw "
           "of opaque, pixel-aligned rectangles also skips tile binning. The table shows earlier → current "
           "median µs per frame. These are separate runs on the same hosts. Changes in system load can affect the difference.")
    yield ""
    yield row("Earlier report", "60 tiles", "320 bars", "960 tiles")
    yield row("---", "---:", "---:", "---:")
    for stem, current in published.items():
        path = ROOT / "benchmarks/results/baseline" / (stem + ".json")
        if not path.is_file():
            continue
        earlier = json.loads(path.read_bytes())
        if earlier["host"] != current["host"] or earlier["pixels"] != benchmark.PIXELS:
            raise ValueError("Baseline configuration mismatch")
        before, after = [data["rows"]["nuski"]["samples"] for data in (earlier, current)]
        for key in benchmark.PIXELS:
            cell(before[key])
        yield row(f"[{HOSTS[stem]}]({path.relative_to(ROOT).as_posix()})",
                  *(f'{before[k]["p50"]:,.1f} → {after[k]["p50"]:,.1f}' for k in benchmark.PIXELS))
    yield ""


def tables():
    published = reports()
    for stem, data in published.items():
        validate(data)
        yield from host_rows(stem, data)
    yield from baseline_rows(published)
    yield "### Nuski application workloads"
    yield ""
    yield ("Median µs per operation across 25 iterations of [bench_nuski](tests/bench_nuski.cpp). "
           "These are separate Nuski-only tests. The list, table and chart timings stop at draw-list "
           "generation. The 1080p tests render pixels and verify matching full and incremental output.")
    yield ""
    yield row("Operation", *(HOSTS[key] for key in published))
    yield row("---", *(["---:"] * len(published)))
    for label, key, stat in INTERNAL:
        values = [data["internal"][key] for data in published.values()]
        if any(entry["iterations"] != 25 for entry in values):
            raise ValueError("Expected 25 internal iterations")
        yield row(label, *(f"{entry[stat]:,.1f}" for entry in values))


def binary_sizes():
    report = json.loads((ROOT / "docs/assets/linux-binary-sizes.json").read_bytes())
    yield row("Linux executable", "Before strip", "Stripped")
    yield row("---", "---:", "---:")
    for name in ("nuski_minimal", "nuski_managed_minimal", "nuski_settings",
                 "desktop-nuski", "compare-nuski", "nuski_bench",
                 "nuski_gallery", "nuski_gallery_apex"):
        binary = report["binaries"][name]
        sizes = [f"{binary[key] / 2**20:.2f} MiB" for key in ("bytes", "strippedBytes")]
        yield row(f"`{name}`", *sizes)


def replace_table(current, name, lines):
    start, end = f"<!-- {name}:start -->", f"<!-- {name}:end -->"
    before, rest = current.split(start)
    _, after = rest.split(end)
    return before + start + "\n\n" + "\n".join(lines) + "\n\n" + end + after


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Fail if a table is stale")
    args = parser.parse_args()
    path = ROOT / "README.md"
    current = path.read_text(encoding="utf-8")
    updated = replace_table(current, "windows-results", windows_tables())
    updated = replace_table(updated, "metal-results", metal_tables())
    updated = replace_table(updated, "desktop-results", desktop_tables())
    updated = replace_table(updated, "benchmark-results", tables())
    updated = replace_table(updated, "binary-sizes", binary_sizes())
    if not args.check:
        path.write_text(updated, encoding="utf-8")
    elif updated != current:
        raise SystemExit("Stale README tables. Run python3 scripts/benchmark_tables.py")


if __name__ == "__main__":
    main()
