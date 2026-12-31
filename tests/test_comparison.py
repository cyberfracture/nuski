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
import benchmark_continuous as continuous
import benchmark_desktop as desktop
import benchmark_d3d12 as d3d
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


def gui_steps(binary, steps, *args):
    lines = [json.dumps(dict(jsonrpc="2.0", id=i, method=op, params=params))
             for i, (op, params) in enumerate(steps)]
    run = subprocess.run([binary, "--agent-stdio", *args], timeout=60,
                         input="\n".join(lines) + "\n", stdout=subprocess.PIPE, encoding="utf-8", check=True)
    return [json.loads(line)["result"] for line in run.stdout.splitlines()]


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
    results = gui_steps(binary, steps, "--report", report)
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

    def test_desktop_peak_below_long_gap_threshold(self):
        samples = {key: desktop.summarize([550.] * 120, 165) for key in desktop.KEYS}
        samples["bars"] = desktop.summarize([550.] * 119 + [6426.1], 165)
        probe = dict(samples=samples, version="test", api="D3D12", process=[dict(firstCallbackMs=75)])
        self.assertTrue(tables.desktop_row("nuski", probe).endswith("| 6.43 | 0 | 75.0 |"))

    def test_windows_adapter_identity(self):
        rows = {}
        sample = dict(desktop_sample("D3D12"), adapterId="123", device="Same name")
        desktop.append(rows, "nuski", sample, {})
        with self.assertRaisesRegex(ValueError, "different adapters"):
            desktop.append(rows, "qt", dict(sample, adapterId="124"), {})
        desktop.append(rows, "qt", dict(sample, backend="D3D11"), {})
        with self.assertRaisesRegex(ValueError, "changed"):
            desktop.append(rows, "nuski", dict(sample, adapterId="124"), {})
        with self.assertRaisesRegex(ValueError, "adapter ID"):
            desktop.append({}, "nuski", desktop_sample("D3D12"), {})

    def test_windows_comparisons(self):
        folder = ROOT / "benchmarks/results/desktop"
        a, b = [json.loads((folder / f"windows-qt-{api}.json").read_bytes())
                for api in ("d3d12", "d3d11")]
        tables.verify_windows_pair(a, "D3D12")
        tables.verify_windows_pair(b, "D3D11")
        self.assertEqual(tables.windows_identity(a), tables.windows_identity(b))
        b["rows"]["qt"]["adapterId"] = str(int(b["rows"]["nuski"]["adapterId"]) + 1)
        with self.assertRaisesRegex(ValueError, "same adapter"):
            tables.verify_windows_pair(b, "D3D11")
        b["rows"]["qt"]["adapterId"] = b["rows"]["nuski"]["adapterId"]
        with self.assertRaises(ValueError):
            tables.verify_windows_pair(b, "D3D12")
        b["rows"]["qt"]["binarySha256"] = "00" * 32
        self.assertNotEqual(tables.windows_identity(a), tables.windows_identity(b))
        a["rows"]["nuski"]["samples"]["tiles"]["us"].pop()
        with self.assertRaises(ValueError):
            tables.verify_windows_pair(a, "D3D12")

    def test_windows_report_provenance(self):
        folder = ROOT / "benchmarks/results"
        pair = json.loads((folder / "desktop/windows-qt-d3d12.json").read_bytes())
        trace = json.loads((folder / "d3d12/windows-gpu.json").read_bytes())
        stable = json.loads((folder / "d3d12/windows-stability.json").read_bytes())
        tables.verify_windows_support(pair, stable, trace)
        with self.assertRaisesRegex(ValueError, "same adapter"):
            tables.verify_windows_support(pair, stable, dict(trace, device="Other GPU"))
        with self.assertRaisesRegex(ValueError, "same adapter"):
            tables.verify_windows_support(pair, dict(stable, gpuPreference="high-performance"), trace)
        with self.assertRaisesRegex(ValueError, "same source"):
            tables.verify_windows_support(pair, stable, dict(trace, baseSourceSha256="00" * 32))
        with self.assertRaisesRegex(ValueError, "verified"):
            tables.verify_windows_support(pair, dict(stable, verifiedBuild=False), trace)
        with self.assertRaisesRegex(ValueError, "separate executable"):
            tables.verify_windows_support(pair, stable, dict(trace, binarySha256=pair["rows"]["nuski"]["binarySha256"]))
        with self.assertRaisesRegex(ValueError, "layout"):
            tables.verify_windows_support(pair, stable, dict(trace, columns=trace["columns"][::-1]))
        frames = trace["frames"]["default"]["bars"]
        frames[0][1] = -1
        with self.assertRaisesRegex(ValueError, "timing"):
            tables.verify_windows_support(pair, stable, trace)
        frames.pop(0)
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            tables.verify_windows_support(pair, stable, trace)

    def test_windows_summary_uses_each_launch(self):
        def probe(values):
            series = {"us": [x for x in values for _ in range(120)], "p50": 2}
            return {"api": "D3D12", "samples": dict.fromkeys(desktop.KEYS, series)}

        data = {"rows": {"nuski": probe([1, 2, 3]), "qt": probe([2, 2, 2])}}
        summary = tables.windows_summary(data)
        self.assertIn("3 of 9", summary)
        self.assertNotIn("shorter", summary)

    def test_launch_peak_and_p99_can_disagree(self):
        def probe(interval, peak):
            series = desktop.summarize(([interval] * 119 + [peak]) * 6, 165)
            return {"api": "D3D12", "samples": dict.fromkeys(desktop.KEYS, series)}

        data = {"rows": {"nuski": probe(500, 3500), "qt": probe(1500, 2500)}}
        summary = tables.windows_summary(data)
        self.assertIn("lower P99 in 18 of 18", summary)
        self.assertIn("lower maximum in 0 of 18", summary)
        self.assertEqual(desktop.summarize([500] * 713 + [3500] * 7, 165)["p99"], 500)
        self.assertEqual(desktop.summarize([500] * 712 + [3500] * 8, 165)["p99"], 3500)

    def test_qt_loop_controls(self):
        pairs = tables.windows_pairs("windows-rtx", "high-performance")
        self.assertIn("basic-windows-rtx-qt-d3d12.json", "\n".join(tables.windows_controls(pairs)))
        row = pairs[0]["rows"]["nuski"]
        row["adapterId"] = str(int(row["adapterId"]) + 1)
        with self.assertRaisesRegex(ValueError, "same RTX adapter"):
            list(tables.windows_controls(pairs))

    def test_windows_process_medians(self):
        samples = [dict(activeCpuMs=c, activeWallMs=w, rssBytes=42 * 2**20)
                   for c, w in ((2, 4), (1, 100), (6, 10))]
        self.assertEqual(tables.process_row("GPU", "nuski", samples),
                         "| GPU | Nuski | 2.0 | 10.0 | 50.0 | 42.0 |")
        for invalid in ({}, dict(samples[0], activeWallMs=0), dict(samples[0], activeCpuMs=float("nan"))):
            with self.assertRaisesRegex(ValueError, "process counters"):
                tables.process_row("GPU", "nuski", [invalid])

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


class D3dComparison(unittest.TestCase):
    def test_continuous_decoder(self):
        device = dict(version="1.3", backend="D3D12", size=[1200, 750], frames=3456, adapterId="1", device="GPU")
        output = json.dumps(device) + "\n" + "".join(f"OBS {i * 25.25} 5 10\n" for i in range(3456))
        identity, entry = continuous.decode(output, 1, 0, 0)
        self.assertEqual(identity["adapterId"], "1")
        self.assertEqual(entry["intervalsUs"], [25.25] * 3455)
        for invalid in (output.replace("D3D12", "Software"), output.rsplit("OBS ", 1)[0]):
            with self.assertRaises(ValueError):
                continuous.decode(invalid, 1, 0, 0)

    @staticmethod
    def output(mode, device="Fixture"):
        sample = dict(desktop_sample("D3D12"), adapterId="42", device=device)
        rows = [json.dumps(sample), f"D3D12\t{device}\t432"]
        path = {"general": 0, "blend": 1, "default": 2}[mode]
        rows.extend(f"FRAME {i} {path} {i+1} 0 3" for i in range(432))
        return "\n".join(rows)

    def test_trace_timing(self):
        identity, scenes = d3d.decode(self.output("default"), "default")
        self.assertEqual(identity, ("Fixture", "42", [960, 600], "test"))
        self.assertEqual(scenes["tiles"][0], [25, 0, 3, 100])
        self.assertEqual(scenes["bars"][0], [169, 0, 3, 200])
        self.assertEqual(scenes["dense"][-1], [432, 0, 3, 419])

    def test_trace_validation(self):
        output = self.output("blend")
        for bad in ("FRAME 1 1 1 0 3", "FRAME 0 1 0 0 3", "FRAME 0 1 nan 0 3",
                    "FRAME 0 1 1 -1 3", "FRAME 0 0 1 0 3", ""):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                d3d.decode(output.replace("FRAME 0 1 1 0 3", bad), "blend")
        with self.assertRaises(ValueError):
            d3d.decode(output.replace("D3D12", "Software"), "blend")

    def test_reject_stale_trace_binary(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            probe = folder / "desktop-nuski.exe"
            probe.write_bytes(b"probe")
            manifest = dict(sourceSha256=benchmark.source_digest(), binarySha256=d3d.sha256(probe))
            benchmark.write_report(folder / "d3d12-build.json", manifest)
            probe.write_bytes(b"replacement")
            output = folder / "d3d12.json"
            output.write_text("previous run")
            args = benchmark.parse(["--build-dir", temp, "--run-only", "--output", str(output)])
            with self.assertRaisesRegex(ValueError, "Stale D3D12 probe"):
                d3d.run(args)
            self.assertEqual(output.read_text(), "previous run")

    def test_trace_launch_order(self):
        calls = []

        def launch(*args, **kwargs):
            calls.append(kwargs["env"]["NUSKI_D3D12_PATH"])
            return self.output(calls[-1])

        with patch.object(subprocess, "check_output", side_effect=launch):
            _, rows = d3d.collect("fixture", 3)
        self.assertEqual(calls, [d3d.MODES[(i + j) % 3] for i in range(3) for j in range(3)])
        self.assertEqual(len(rows["blend"]["bars"]), 360)
        with patch.object(subprocess, "check_output", side_effect=[
                self.output("general"), self.output("blend", "Other")]):
            with self.assertRaisesRegex(ValueError, "changed"):
                d3d.collect("fixture", 1)


class WindowsWorkbench(unittest.TestCase):
    trace = ROOT / "benchmarks/results/d3d12/windows-gpu.json"

    def setUp(self):
        if not GUI:
            self.skipTest("Requires the workbench")

    def test_visible_report_buttons(self):
        # Exercise automatic discovery. An explicit --report would bypass the menu.
        steps = [("view.configure", {"width": 930, "height": 740, "scale": 1.25})]
        expected = []
        for api in ("d3d12", "d3d11"):
            path = ROOT / f"benchmarks/results/desktop/windows-qt-{api}.json"
            rows = json.loads(path.read_bytes())["rows"]
            median = rows["qt"]["samples"]["dense"]["p50"]
            expected.append((f"qt-{api}", f"Qt {median / 1000:.2f}"))
        expected.extend([("d3d12-gpu", "GPU DRAW"), ("d3d12-stability", "desktop interval"),
                         ("m4-metal", "GPU TIME")])
        for name, _ in expected:
            steps.extend([("input.click", {"id": f"bench/{name}"}),
                          ("tree.snapshot", {"rootId": "bench/ranking", "maxDepth": 0, "format": "json"}),
                          ("audit.passive", {"strictSemanticIds": True, "checkDuplicateSemanticIds": True})])
        results = gui_steps(GUI, steps)
        for i, (name, label) in enumerate(expected):
            self.assertIn(label, results[2 + 3*i]["nodes"][0]["name"], name)
            self.assertTrue(results[3 + 3*i]["passed"], results[3 + 3*i])

    def test_reference_gpu_switch(self):
        steps = [("view.configure", {"width": 930, "height": 740, "scale": 1.25}),
                 ("input.click", {"id": "bench/qt-d3d12"}),
                 ("input.key", {"id": "bench/gpu", "key": "Right"})]
        system = "tree.snapshot", {"rootId": "bench/system", "maxDepth": 0, "format": "json"}
        audit = "audit.passive", {"strictSemanticIds": True, "checkDuplicateSemanticIds": True}
        steps.extend([system, audit])
        for shortcut in ("qt-d3d11", "d3d12-gpu", "d3d12-stability"):
            steps.extend([("input.click", {"id": "bench/" + shortcut}), system, audit])
        steps.extend([("input.key", {"id": "bench/gpu", "key": "Left"}), system, audit])
        results = gui_steps(GUI, steps)
        for i, device in enumerate(["3060"] * 4 + ["Iris"]):
            self.assertIn(device, results[3 + 3*i]["nodes"][0]["name"])
            self.assertTrue(results[4 + 3*i]["passed"], results[4 + 3*i])

    def test_mismatched_gpu_report(self):
        path = ROOT / "benchmarks/results/desktop/windows-rtx-qt-d3d12.json"
        data = json.loads(path.read_bytes())
        data["rows"]["qt"]["adapterId"] = str(int(data["rows"]["nuski"]["adapterId"]) + 1)
        with tempfile.TemporaryDirectory() as tmp:
            invalid = Path(tmp) / "different.json"
            benchmark.write_report(invalid, data)
            run = subprocess.run([GUI, "--report", invalid, "--headless-audit"], timeout=30)
            self.assertNotEqual(run.returncode, 0)

    def test_find_peak(self):
        status = ("tree.snapshot", {"rootId": "bench/status", "maxDepth": 0, "format": "json"})
        steps = [("input.key", {"id": "bench/d3d12", "key": "Right"})] * 3
        steps.extend([("input.click", {"id": "bench/peak"}), status,
                      ("input.click", {"id": "bench/reset"}), status])
        output = gui_steps(GUI, steps, "--report", self.trace)
        frames = json.loads(self.trace.read_bytes())["frames"]["default"]["dense"]
        index = max(range(len(frames)), key=lambda i: frames[i][3])
        message = output[-3]["nodes"][0]["name"]
        self.assertIn(f"Run {index // 120 + 1}   ·   Sample {index % 120 + 1}   ·   x {index + 1}", message)
        for name, value in zip(("GPU", "DXGI", "Present", "Interval"), frames[index], strict=True):
            self.assertIn(f"{name} {value:.1f} µs", message)
        self.assertNotIn("Sample ", output[-1]["nodes"][0]["name"])

    def test_continuous_peak(self):
        path = ROOT / "benchmarks/results/d3d12/windows-rtx-continuous.json"
        data = json.loads(path.read_bytes())
        peak, launch, callback = max((v, item["launch"], i + 1) for item in data["launches"]
                                     for i, v in enumerate(item["intervalsUs"], 1)
                                     if (item["rotation"] + i // 144) % 3 == 2)
        status = "tree.snapshot", {"rootId": "bench/status", "maxDepth": 0, "format": "json"}
        results = gui_steps(GUI, [("input.click", {"id": "bench/peak"}), status,
                                  ("input.click", {"id": "bench/reset"}), status], "--report", path)
        message = results[1]["nodes"][0]["name"]
        self.assertIn(f"Launch {launch}   ·   Cycle {(callback - 1) // 432 + 1}   ·   Callback {callback}", message)
        self.assertIn(f"{peak / 1000:.3f} ms callback interval", message)
        self.assertIn("of 20730 intervals", results[3]["nodes"][0]["name"])

    def test_continuous_csv(self):
        path = ROOT / "benchmarks/results/d3d12/windows-continuous.json"
        data = json.loads(path.read_bytes())
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "sustained.csv"
            subprocess.run([GUI, "--report", path, "--csv", output], check=True, timeout=30)
            with output.open() as stream:
                rows = csv.DictReader(stream)
                for entry in data["launches"]:
                    self.check_continuous_rows(rows, entry)
                self.assertIsNone(next(rows, None))

    def check_continuous_rows(self, rows, entry):
        for i, us in enumerate(entry["intervalsUs"], 1):
            record = next(rows)
            self.assertEqual((int(record["launch"]), int(record["delay_ms"]), int(record["callback"])),
                             (entry["launch"], entry["delayMs"], i + 1))
            scene = desktop.KEYS[(entry["rotation"] + i // 144) % 3]
            self.assertEqual((int(record["cycle"]), record["scene"], int(record["phase"]), float(record["callback_us"])),
                             (1 + i // 432, scene, i % 144, us))

    def test_continuous_corruption(self):
        path = ROOT / "benchmarks/results/d3d12/windows-continuous.json"
        data = json.loads(path.read_bytes())
        item = data["launches"][0]
        with tempfile.TemporaryDirectory() as tmp:
            invalid = Path(tmp) / "invalid.json"
            for change in ({"rotation": 1}, {"intervalsUs": item["intervalsUs"][1:]},
                           {"intervalsUs": [-1, *item["intervalsUs"][1:]]}):
                bad = dict(data, launches=[dict(item, **change), *data["launches"][1:]])
                with self.assertRaises(ValueError):
                    continuous.verify(bad)
                continuous.save(invalid, bad)
                run = subprocess.run([GUI, "--report", invalid, "--headless-audit"], timeout=30)
                self.assertNotEqual(run.returncode, 0)

    def test_desktop_peak(self):
        path = ROOT / "benchmarks/results/desktop/windows-qt-d3d12.json"
        steps = [("input.click", {"id": "bench/peak"}),
                 ("tree.snapshot", {"rootId": "bench/status", "maxDepth": 0, "format": "json"})]
        output = gui_steps(GUI, steps, "--report", path)
        data = json.loads(path.read_bytes())["rows"]["nuski"]["samples"]["dense"]["us"]
        message = output[-1]["nodes"][0]["name"]
        self.assertIn(f"x {data.index(max(data)) + 1}", message)
        self.assertIn(f"{max(data) / 1000:.3f} ms callback interval", message)

    def test_desktop_tail_summary(self):
        path = ROOT / "benchmarks/results/desktop/windows-rtx-qt-d3d12.json"
        steps = [("input.key", {"id": "bench/metric", "key": "Right"})] * 2
        steps.append(("tree.snapshot", {"rootId": "bench/status", "maxDepth": 0, "format": "json"}))
        status = gui_steps(GUI, steps, "--report", path)[-1]["nodes"][0]["name"]
        data = json.loads(path.read_bytes())
        samples = data["rows"]["nuski"]["samples"]["dense"]
        count = sum(us > 1e6 / data["refreshHz"] for us in samples["us"])
        self.assertIn(f'P99 {samples["p99"] / 1000:.3f} ms', status)
        self.assertIn(f'Max {samples["maxUs"] / 1000:.3f} ms', status)
        self.assertIn(f"{count} of 720 intervals", status)

    def test_launch_chart(self):
        path = ROOT / "benchmarks/results/desktop/windows-qt-d3d12.json"
        chart = "tree.snapshot", {"rootId": "bench/chart", "maxDepth": 0, "format": "json"}
        right = "input.key", {"id": "bench/metric", "key": "Right"}
        steps = [("view.configure", {"width": 930, "height": 740, "scale": 1.25}),
                 ("input.key", {"id": "bench/history-mode", "key": "Right"}), chart, right,
                 chart, right, chart, ("audit.passive", {"strictSemanticIds": True}),
                 ("input.click", {"id": "bench/peak"}), chart]
        output = gui_steps(GUI, steps, "--report", path)
        data = json.loads(path.read_bytes())
        samples = data["rows"]["nuski"]["samples"]["dense"]["us"]
        for i, label in enumerate(("Median", "P95", "P99")):
            name = output[2 + 2*i]["nodes"][0]["name"]
            self.assertIn(label + " per launch", name)
            expected = []
            for start in range(0, len(samples), 120):
                run = sorted(samples[start:start + 120])
                us = ((run[59] + run[60]) / 2, run[113], run[118])[i]
                expected.append(us / 1000)
            actual = name.split("Nuski ")[1].split(". Qt")[0].split()
            self.assertEqual(len(actual), len(expected))
            for text, ms in zip(actual, expected, strict=True):
                self.assertAlmostEqual(float(text), ms, delta=0.000501)
        self.assertTrue(output[7]["passed"], output[7])
        self.assertIn("callback intervals", output[9]["nodes"][0]["name"])

    def test_d3d12_chart_and_export(self):
        steps = []
        for _ in range(4):
            steps.append(("tree.snapshot", {"rootId": "bench/ranking", "maxDepth": 0, "format": "json"}))
            steps.append(("input.key", {"id": "bench/d3d12", "key": "Right"}))
        results = gui_steps(GUI, steps[:-1], "--report", self.trace)
        for name, rank in zip(("GPU DRAW", "DXGI WAIT", "PRESENT", "INTERVAL"), results[::2], strict=True):
            self.assertIn(name, rank["nodes"][0]["name"])
        data = json.loads(self.trace.read_bytes())
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "trace.csv"
            subprocess.run([GUI, "--report", self.trace, "--csv", target], check=True, timeout=30)
            rows = list(csv.DictReader(target.read_text().splitlines()))
            self.assertEqual(len(rows), data["rounds"] * 120 * 3 * 3)
            for row in rows:
                frame = data["frames"][row["case"]][row["scene"]][int(row["frame"]) - 1]
                self.assertEqual([float(v) for v in list(row.values())[4:]], frame)
            data["frames"]["default"]["bars"].pop()
            invalid = Path(tmp) / "incomplete.json"
            benchmark.write_report(invalid, data)
            run = subprocess.run([GUI, "--report", invalid, "--headless-audit"], timeout=30)
            self.assertNotEqual(run.returncode, 0)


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

    def check_d3d_trace(self, report):
        self.assertEqual(report["schema"], "nuski.d3d12.v1")
        self.assertTrue(report["instrumented"])
        self.assertEqual(report["columns"], ["gpuUs", "dxgiWaitUs", "presentUs", "intervalUs"])
        self.assertEqual(set(report["frames"]), {"general", "blend", "default"})
        for scenes in report["frames"].values():
            self.assertEqual(set(scenes), set(desktop.KEYS))
            for frames in scenes.values():
                self.assertEqual(len(frames), report["rounds"] * desktop.COUNT)
                for frame in frames:
                    self.assertEqual(len(frame), 4)
                    self.assertTrue(all(0 <= us < 75e6 for us in frame))
                    self.assertGreater(min(frame[0], frame[3]), 0)

    def test_checked_in_reports(self):
        files = sorted((ROOT / "benchmarks/results").rglob("*.json"))
        self.assertTrue(files)
        for path in files:
            report = json.loads(path.read_bytes())
            if path.parent.name == "metal":
                tables.verify_metal(report)
                continue
            if path.name.endswith("-continuous.json"):
                continuous.verify(report)
                continue
            if path.name.endswith("-gpu.json"):
                self.check_d3d_trace(report)
                continue
            if path.parent.name == "desktop" or path.name.endswith("-stability.json"):
                self.assertEqual(report["schema"], desktop.SCHEMA)
                for row in report["rows"].values():
                    self.assertEqual(len(row["process"]), report["rounds"])
                    for sample in row["samples"].values():
                        self.assertEqual(len(sample["us"]), report["rounds"] * desktop.COUNT)
                        self.assertEqual(desktop.summarize(sample["us"], report["refreshHz"]), sample)
                continue
            self.check_offscreen_report(report)

    def check_offscreen_report(self, report):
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
