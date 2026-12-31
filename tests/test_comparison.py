# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Exercise reference images, timing contracts, chart controls and CSV export."""

import csv
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import benchmark
import benchmark_desktop as desktop
import benchmark_metal as metal
import benchmark_tables as tables

GUI = None
PROBE = None


def reference(count, phase):
    # Independent row-major RGBA construction, using the geometry in the guide.
    surface = bytearray(bytes.fromhex("0f1721ff") * (960 * 600))
    colors = (bytes.fromhex("5f85ffff"), bytes.fromhex("40edbaff"))
    for i in range(count):
        if count == 320:
            w, h = 2, 40 + (37 * i + 73 * phase) % 540
            x, y = 3 * i, 600 - h
        else:
            columns, dx, dy = (10, 96, 100) if count == 60 else (40, 24, 25)
            w, h = dx - 4, dy - 4
            x, y = 2 + i % columns * dx, 2 + i // columns * dy
        line = colors[(i + phase) % 2] * w
        for j in range(y, y + h):
            start = (960 * j + x) * 4
            surface[start:start + len(line)] = line
    value = 2166136261
    for channel in surface:
        value = ((value ^ channel) * 16777619) & 0xffffffff
    return value


def check_gui(binary, report, process=False, metal_view=False):
    def rank():
        return "tree.snapshot", {"rootId": "bench/ranking", "maxDepth": 0, "format": "json"}

    steps = [rank(), ("input.key", {"id": "bench/metric", "key": "Right"}), rank(),
             ("input.key", {"id": "bench/scene", "key": "Left"}), rank(),
             ("input.click", {"id": "bench/reset"}),
             ("view.configure", {"width": 930, "height": 740, "scale": 1.25}),
             ("audit.passive", {"strictSemanticIds": True, "checkDuplicateSemanticIds": True})]
    if process:
        steps[5:5] = [("input.key", {"id": "bench/panel", "key": "Right"}), rank(),
                      ("input.key", {"id": "bench/resources", "key": "Right"}), rank()]
    if metal_view:
        steps[5:5] = [("input.key", {"id": "bench/metal", "key": "Right"}), rank()] * 3
    lines = [json.dumps(dict(jsonrpc="2.0", id=i, method=op, params=params))
             for i, (op, params) in enumerate(steps)]
    run = subprocess.run([binary, "--agent-stdio", "--report", report], timeout=60,
                         input="\n".join(lines) + "\n", stdout=subprocess.PIPE, text=True, check=True)
    results = [json.loads(line)["result"] for line in run.stdout.splitlines()]
    indices = [i for i, (op, _) in enumerate(steps) if op == "tree.snapshot"]
    return [results[i]["nodes"][0]["name"] for i in indices], results[-1]


def desktop_sample(api="Metal"):
    return dict(version="test", backend=api, size=[960, 600], frames=432,
                scenes={key: [100 * (j + 1) + n for n in range(120)] for j, key in enumerate(desktop.KEYS)})


class DesktopComparison(unittest.TestCase):
    def test_default(self):
        self.assertEqual(benchmark.parse([]).suite, "desktop")
        self.assertEqual(benchmark.parse([]).output.name, "desktop.json")
        self.assertEqual(benchmark.parse(["--suite", "offscreen"]).output.name, "comparison.json")
        self.assertNotEqual(desktop.SCHEMA, benchmark.SCHEMA)

    def test_requested_pacing(self):
        for setting, expected in (("1", "QSG_NO_VSYNC=1"), ("0", "toolkit default")):
            with patch.dict(os.environ, QSG_NO_VSYNC=setting):
                self.assertEqual(desktop.requested_pacing("qt", "D3D11"), expected)
                self.assertEqual(desktop.requested_pacing("nuski", "D3D12"), "DXGI interval 0")
                self.assertEqual(desktop.requested_pacing("imgui", "OpenGL"), "GLFW interval 1")

    def test_bad_desktop(self):
        for field, invalid in (("frames", 431), ("size", [1, 600]), ("backend", "Software")):
            data = desktop_sample()
            data[field] = invalid
            with self.assertRaises(ValueError):
                desktop.append({}, "nuski", data, {})
        for sample in (0, -1, True, math.inf, math.nan, "2"):
            data = desktop_sample()
            data["scenes"]["bars"][12] = sample
            with self.assertRaises(ValueError):
                desktop.validate(data)

    def test_mismatched(self):
        rows = {}
        desktop.append(rows, "nuski", desktop_sample(), {})
        with self.assertRaises(ValueError):
            desktop.append(rows, "nuski", desktop_sample("Vulkan"), {})
        with self.assertRaises(ValueError):
            desktop.append(rows, "qt", dict(desktop_sample(), size=[1920, 1200]), {})
        with self.assertRaises(ValueError):
            desktop.append(rows, "imgui", desktop_sample("Software"), {})

    @unittest.skipUnless(sys.platform in ("darwin", "win32"), "Check native CPU time units")
    def test_native_cpu_clock(self):
        first, _ = desktop.process_sample(os.getpid())
        start = time.process_time()
        while time.process_time() - start < .2:
            pass
        last, _ = desktop.process_sample(os.getpid())
        self.assertAlmostEqual(last - first, time.process_time() - start, delta=.05)

    def test_published_percentiles(self):
        values = desktop.summarize([16666.] * 600, 60)
        tables.verify_series(values, 60)
        values["longIntervals"] = 2
        with self.assertRaises(ValueError):
            tables.verify_series(values, 60)
        with self.assertRaises(ValueError):
            tables.verify_series(desktop.summarize([16666.] * 599, 60), 60)

    def test_process_counters(self):
        self.assertEqual(desktop.resources(None, None, None), {})
        self.assertEqual(desktop.resources((0, 5, 0), (1, 0, 0), (2, 1, 0)), {})
        self.assertEqual(desktop.resources((2, 1, 0), (4, 1.5, 3), (5, 1.5, 7)),
                         dict(activeWallMs=2000, activeCpuMs=500, rssBytes=3, idleCpuMs=0, idleWallMs=1000))

    def test_individual_percentiles(self):
        data = desktop.summarize(list(range(1, 101)), 60)
        self.assertEqual([data[k] for k in ("p50", "p95", "p99", "maxUs")], [50.5, 95, 99, 100])
        self.assertEqual(desktop.summarize([25000, 25001], 60)["longIntervals"], 1)
        self.assertNotIn("longIntervals", desktop.summarize([4], None))

    def test_desktop_rounds(self):
        calls = []
        with tempfile.TemporaryDirectory() as folder:
            paths = {key: Path(folder) / key for key in ("nuski", "qt")}
            for path in paths.values():
                path.touch()

            def draw(path):
                calls.append(path.name)
                return desktop_sample(), dict(firstCallbackMs=12, activeCpuMs=10, activeWallMs=100,
                                              rssBytes=1048576, idleCpuMs=0, idleWallMs=1000)

            with patch.object(desktop, "launch", draw), patch("builtins.print"):
                report = desktop.collect(paths, 2, 60)
            self.assertEqual(calls, ["nuski", "qt", "qt", "nuski"])
            self.assertEqual(len(report["rows"]["qt"]["samples"]["bars"]["us"]), 240)
            if GUI:
                self.check_desktop_gui(folder, report)

    def check_desktop_gui(self, folder, report):
        file = Path(folder) / "report.json"
        target = Path(folder) / "desktop.csv"
        report.update(utc="2026-12-30T00:00:00Z", rounds=2,
                      host=dict(cpu="Test", compiler="Test", system="Test"))
        benchmark.write_report(file, report)
        ranks, audit = check_gui(GUI, file, process=True)
        self.assertIn("desktop interval", ranks[0])
        self.assertIn("FIRST ms", ranks[3])
        self.assertIn("CPU %", ranks[4])
        self.assertTrue(audit["passed"], audit)
        subprocess.run([GUI, "--report", file, "--csv", target], check=True, timeout=30)
        rows = list(csv.DictReader(target.read_text().splitlines()))
        self.assertEqual(len(rows), 1440)
        self.assertEqual(rows[120]["round"], "2")
        self.assertEqual(rows[120]["root_cpu_percent"], "10")
        self.assertEqual(rows[120]["root_rss_mib"], "1")
        report["rows"]["qt"]["samples"]["dense"]["p99"] = 0
        benchmark.write_report(file, report)
        result = subprocess.run([GUI, "--report", file, "--headless-audit"], timeout=30)
        self.assertEqual(result.returncode, 2)

    def test_manifest(self):
        with tempfile.TemporaryDirectory() as tmp:
            args = benchmark.parse(["--build-dir", tmp, "--available"])
            stamp = Path(tmp) / "desktop-build.json"
            stamp.write_text('{"binaries":{"qt":"a","nuski":"b"}}')
            self.assertEqual(benchmark.available(args), ["nuski", "qt"])
            stamp.write_text('{"binaries":{"nuski":"b","unknown":"c"}}')
            with self.assertRaises(ValueError):
                benchmark.available(args)

    def test_stale_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            args = benchmark.parse(["--build-dir", tmp, "--run-only"])
            (Path(tmp) / "desktop-build.json").write_text('{"sourceSha256":"outdated"}')
            args.output.write_text("previous")
            with self.assertRaisesRegex(ValueError, "sources changed"):
                benchmark.desktop_report(args, ["nuski"])
            self.assertEqual(args.output.read_text(), "previous")


class MetalComparison(unittest.TestCase):
    path = ROOT / "benchmarks/results/metal/macos-arm64.json"

    def test_receipts(self):
        with self.assertRaises(ValueError):
            metal.startup("STARTUP 12 0 11")
        self.assertEqual(metal.startup("STARTUP 12 2 9")["pending"], 1)
        frame = metal.decode_frame("FRAME 0 1 0.02 1.021 0.00004 1.033 60 1", 0)
        for malformed in ("0 1 0.1 1.01 0.2 2", "1 1 0 1 0.1 2", "0 1 0 2 0.1 1.99",
                          "0 1 0 1 0.1 nan", "0 1 0 1 0 2"):
            with self.assertRaises(ValueError):
                metal.decode_frame("FRAME " + malformed + " 0 0", 0)
        with self.assertRaises(ValueError):
            metal.intervals([frame, frame])
        stats = metal.stats([frame], [20])
        self.assertEqual(stats["hz"], 50)
        self.assertAlmostEqual(stats["hostUs"]["p50"], 1000)
        self.assertAlmostEqual(stats["ageMs"]["p50"], 33)

    def test_missing_presentations(self):
        frames = [[i, 0, i, .00001, shown, 0, 0] for i, shown in enumerate((1, 0, -1, 4))]
        gaps = metal.intervals(frames)
        self.assertEqual(gaps, [])
        stats = metal.stats(frames, gaps)
        self.assertIsNone(stats["hz"])
        self.assertEqual((stats["presented"], stats["dropped"], stats["pending"]), (2, 1, 1))
        self.assertEqual(stats["gpuUs"]["n"], 4)
        self.assertEqual(stats["ageMs"]["n"], 2)

    def test_invalid_metal_report(self):
        data = json.loads(self.path.read_bytes())
        data["summary"]["render"]["bars"]["gpuUs"]["p50"] = 1
        with self.assertRaisesRegex(ValueError, "Stale Metal summary"):
            tables.verify_metal(data)
        data["launches"][0]["startup"]["presented"] = 0
        with self.assertRaisesRegex(ValueError, "Missing first presentation"):
            tables.verify_metal(data)
        data["launches"][0]["drawables"] = 2
        with self.assertRaisesRegex(ValueError, "buffering"):
            tables.verify_metal(data)

    def test_charts_and_export(self):
        if not GUI:
            self.skipTest("Requires the workbench")
        ranks, audit = check_gui(GUI, self.path, metal_view=True)
        for name, rank in zip(("GPU TIME", "HOST TIME", "DRAWABLE WAIT", "FRAME AGE"), ranks[2:], strict=True):
            self.assertIn(name, rank)
        self.assertTrue(audit["passed"], audit)
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "metal.csv"
            subprocess.run([GUI, "--report", self.path, "--csv", target], check=True, timeout=30)
            rows = list(csv.DictReader(target.read_text().splitlines()))
        self.assertEqual(len(rows), 9000)
        self.assertEqual(rows[0]["case"], "reference")
        frame = json.loads(self.path.read_bytes())["launches"][0]["frames"][metal.WARM]
        self.assertAlmostEqual(float(rows[0]["frame_age_us"]), (frame[4] - frame[0]) * 1e6, places=4)


class Comparison(unittest.TestCase):
    def test_golden_images(self):
        for key, count in (("tiles", 60), ("bars", 320), ("dense", 960)):
            self.assertEqual(benchmark.PIXELS[key], [reference(count, p) for p in range(2)])

    def test_invalid(self):
        for invalid in (math.inf, math.nan, -1, 0, "42", True):
            with self.assertRaises(ValueError):
                benchmark.validate("tiles", dict(pixels=benchmark.PIXELS["tiles"], us=[invalid] * 25))
        with self.assertRaises(ValueError):
            benchmark.validate("tiles", dict(pixels=[1, 2], us=[1] * 25))
        with self.assertRaises(ValueError):
            benchmark.validate("tiles", dict(pixels=benchmark.PIXELS["tiles"], us=[1]))
        self.assertEqual(benchmark.summarize([1, 3, 5, 7])["p50"], 4)
        self.assertEqual(benchmark.summarize(list(range(1, 101)))["p95"], 95)

    def test_round_order(self):
        names = list(benchmark.NAMES)
        calls = []

        def draw(path):
            calls.append(path.stem.removeprefix("compare-"))
            data = {key: dict(pixels=values, us=[len(calls)] * 25) for key, values in benchmark.PIXELS.items()}
            return dict(version="test", **data)

        with patch.object(benchmark, "run_probe", draw), patch("builtins.print"):
            rows = benchmark.collect(ROOT, names, 5)
        self.assertEqual(calls, [names[(r + i) % 5] for r in range(5) for i in range(5)])
        self.assertEqual(rows["nuski"]["samples"]["bars"]["us"][::25], [1, 10, 14, 18, 22])

    def test_failed_run_preserves_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "comparison.json"
            output.write_text("previous")
            args = benchmark.parse(["--build-dir", tmp, "--suite", "offscreen", "--run-only", "--output", str(output)])
            data = {"version": "test", "tiles": {"pixels": [0, 0]}}
            with patch.object(benchmark, "system_info", return_value={}), patch.object(benchmark, "run_probe", return_value=data):
                with self.assertRaisesRegex(ValueError, "pixel mismatch"):
                    benchmark.measure(args, ["nuski"])
            self.assertEqual(output.read_text(), "previous")

    def test_production_probe(self):
        if not PROBE:
            self.skipTest("Requires a compiled probe")
        data = benchmark.run_probe(PROBE)
        for key in benchmark.PIXELS:
            benchmark.validate(key, data[key])

    def test_checked_in_reports(self):
        files = sorted((ROOT / "benchmarks/results").rglob("*.json"))
        self.assertTrue(files)
        for path in files:
            report = json.loads(path.read_bytes())
            if path.parent.name == "metal":
                tables.verify_metal(report)
                continue
            if path.parent.name == "desktop":
                self.assertEqual(report["schema"], desktop.SCHEMA)
                for row in report["rows"].values():
                    self.assertEqual(len(row["process"]), report["rounds"])
                    for sample in row["samples"].values():
                        self.assertEqual(len(sample["us"]), report["rounds"] * desktop.COUNT)
                        self.assertEqual(desktop.summarize(sample["us"], report["refreshHz"]), sample)
                continue
            self.assertEqual(report["schema"], benchmark.SCHEMA)
            self.assertEqual(report["pixels"], benchmark.PIXELS)
            self.assertEqual(list(report["rows"]), report["order"])
            for row in report["rows"].values():
                for key in benchmark.PIXELS:
                    data = row["samples"][key]
                    self.assertEqual(len(data["us"]), report["rounds"] * 25)
                    self.assertEqual(benchmark.summarize(data["us"]), data)

    def test_charts(self):
        if not GUI:
            self.skipTest("Requires the workbench")
        path = ROOT / "benchmarks/results/macos-arm64.json"
        ranks, audit = check_gui(GUI, path)
        self.assertIn("Median", ranks[0])
        self.assertIn("P95", ranks[1])
        self.assertNotEqual(ranks[1], ranks[2])
        self.assertTrue(audit["passed"], audit)

    def test_export(self):
        if not GUI:
            self.skipTest("Requires the workbench")
        path = ROOT / "benchmarks/results/macos-arm64.json"
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "all scenes.csv"
            subprocess.run([GUI, "--report", path, "--csv", output], check=True, timeout=30)
            report = json.loads(path.read_bytes())
            rows = list(csv.DictReader(output.read_text().splitlines()))
            self.assertEqual(len(rows), 3 * len(report["rows"]) * report["rounds"] * 25)
            self.assertEqual(rows[0]["framework"], "Nuski")
            report["rows"]["nuski"]["samples"]["tiles"]["p50"] = 0
            bad = Path(tmp) / "invalid.json"
            bad.write_text(json.dumps(report))
            result = subprocess.run([GUI, "--report", bad, "--headless-audit"], timeout=30)
            self.assertEqual(result.returncode, 2)


if __name__ == "__main__":
    if len(sys.argv) == 3:
        GUI, PROBE = sys.argv[1:]
    unittest.main(argv=sys.argv[:1])
