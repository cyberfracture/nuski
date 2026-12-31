#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Regenerate only the measured tables in the README from published JSON."""
import argparse
import json
import statistics
from pathlib import Path

import benchmark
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
    for key, values in data["rows"].items():
        verify_probe(key, values, data, offscreen["rows"][key])


def verify_identity(key, values, reference):
    if values["webview"] != reference["webview"]:
        raise ValueError("WebView version mismatch")
    if len(bytes.fromhex(reference["binarySha256"])) != 32:
        raise ValueError("Missing offscreen executable fingerprint")
    if key in {"tauri", "slint"} and values["binarySha256"] != reference["binarySha256"]:
        raise ValueError("Expected shared Rust executable")
    if values["requestedPacing"] == "QSG_NO_VSYNC=1" and key == "qt":
        return
    expected = "toolkit default" if key == "qt" else desktop.requested_pacing(key, values["api"])
    if values["requestedPacing"] != expected:
        raise ValueError("Unexpected presentation policy")


def verify_probe(key, values, data, reference):
    verify_identity(key, values, reference)
    if values["endpoint"] != desktop.ENDPOINTS[key] or values["api"] not in desktop.APIS[key]:
        raise ValueError("Unexpected callback or graphics API")
    if values["size"] != data["size"] or values["version"] != reference["version"]:
        raise ValueError("Frame size or version mismatch")
    if len(bytes.fromhex(values["binarySha256"])) != 32 or len(values["process"]) != data["rounds"]:
        raise ValueError("Missing executable fingerprint or round")
    if any(not 0 < p["firstCallbackMs"] < 75000 for p in values["process"]):
        raise ValueError("Invalid first callback")
    for scene in desktop.KEYS:
        entry = values["samples"][scene]
        verify_series(entry, data["refreshHz"])


def verify_series(entry, hz):
    samples = entry["us"]
    if len(samples) != 600 or any(type(x) not in (float, int) or not 0 < x < 75e6 for x in samples):
        raise ValueError("Expected 600 desktop intervals")
    if desktop.summarize(samples, hz) != entry:
        raise ValueError("Stale desktop summary")


def desktop_row(key, values):
    samples = values["samples"]
    latency = statistics.median(p["firstCallbackMs"] for p in values["process"])
    gaps = sum(samples[k]["longIntervals"] for k in desktop.KEYS)
    times = [" / ".join(f'{samples[k][p] / 1000:.2f}' for p in ("p50", "p95", "p99"))
             for k in desktop.KEYS]
    return row(LABELS[key] + " " + values["version"], values["api"], *times, str(gaps), f"{latency:.1f}")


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
        yield row("Framework", "API", "60 tiles", "320 bars", "960 scrolling tiles", "Long gaps", "First (ms)")
        yield row("---", "---", "---:", "---:", "---:", "---:", "---:")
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
        gpu = [f'{samples[name]["gpuUs"]["p50"]:.2f}' for name in metal.SCENES]
        dense = samples["dense"]
        age = " / ".join(f'{dense["ageMs"][p]:.2f}' for p in ("p50", "p99"))
        hz = f'{dense["hz"]:.2f}' if dense["hz"] else "n/a"
        yield row(label, *gpu, f'{dense["hostUs"]["p50"]:.2f}', f'{dense["waitMs"]["p50"]:.2f}', age, hz)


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
    updated = replace_table(current, "metal-results", metal_tables())
    updated = replace_table(updated, "desktop-results", desktop_tables())
    updated = replace_table(updated, "benchmark-results", tables())
    updated = replace_table(updated, "binary-sizes", binary_sizes())
    if not args.check:
        path.write_text(updated, encoding="utf-8")
    elif updated != current:
        raise SystemExit("Stale README tables. Run python3 scripts/benchmark_tables.py")


if __name__ == "__main__":
    main()
