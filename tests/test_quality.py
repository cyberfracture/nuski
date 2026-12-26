# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Prove regressions fail the quality checks, including incomplete test reports."""

import io
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tests"))

import check_api_compat as compat
import check_contracts as contracts
import compile_shaders as shaders
import compare_frames as frames
import quality
import test_apex_sweep as apex
import test_benchmarks as benchmarks
import test_gallery as gallery


class QualityTests(unittest.TestCase):
    def setUp(self):
        capture = patch("sys.stdout", new_callable=io.StringIO)
        capture.start()
        self.addCleanup(capture.stop)

    def test_unregistered_tests(self):
        with tempfile.TemporaryDirectory() as folder:
            tests = Path(folder)
            (tests / "test_x.cpp").touch()
            (tests / "test_y.py").touch()
            (tests / "suites.cmake").write_text("nuski_test_suite(core unit)\n# nuski_test_suite(ui orphan)\n")
            (tests / "orphan.cmake").write_text('add_test(NAME y COMMAND python "tests/test_y.py")\n')
            cmake = tests / "unit.cmake"
            cmake.write_text("add_executable(test_x tests/test_x.cpp)\n# test_y.py\n", encoding="utf-8")
            self.assertEqual(2, len(list(contracts.unregistered_tests(tests))))
            with cmake.open("a", encoding="utf-8") as target:
                target.write("add_test(NAME x COMMAND test_x)\n")
            self.assertIn("test_y.py", next(contracts.unregistered_tests(tests)))
            with cmake.open("a", encoding="utf-8") as target:
                target.write('add_test(NAME y COMMAND python "tests/test_y.py")\n')
            self.assertEqual([], list(contracts.unregistered_tests(tests)))

    def test_piped_test_driver(self):
        fragment = ("add_executable(test_x tests/test_x.cpp)\n"
                    "add_test(NAME vector COMMAND python driver.py $<TARGET_FILE:test_x>)")
        self.assertIn("test_x.cpp", contracts.registered_sources(fragment))

    def test_source_boundaries(self):
        valid = '#include "window_base.h"\n// dlopen("libwrong.so", 0)\n'
        valid += '/* #include "old.cpp" */\n::dlopen(\n "libwayland-client.so.0", flags);'
        valid += '\nauto example = R"src(dlopen("example", flags))src";'
        self.assertEqual([], list(contracts.source_errors(valid)))
        for code in ['# include "window.cpp"', '#include <panel.mm>',
                     'dlopen(path, 0)', 'dlopen("libwrong.so", flags)', """char c = '"'; dlopen(p, 0);"""]:
            with self.subTest(code=code):
                self.assertTrue(list(contracts.source_errors(code)))

    def test_module_cycles(self):
        headers = '#include <nuski/gfx/font.h>\n#include "../window/internal.h"\n'
        headers += '/*\n#include "nuski/ui/widget.h"\n*/'
        self.assertEqual({"gfx", "window"}, set(contracts.module_includes(headers)))
        graph = {"ui": {"gfx", "window"}, "window": {"gfx"}, "gfx": {"core"}, "core": set()}
        contracts.check_module_cycles(graph)
        graph["core"].add("ui")
        with self.assertRaisesRegex(ValueError, "Circular module includes") as error:
            contracts.check_module_cycles(graph)
        chain = str(error.exception).split(": ", 1)[1].split(" -> ")
        self.assertEqual(chain[0], chain[-1])
        for source, dependency in zip(chain, chain[1:]):
            self.assertIn(dependency, graph[source])

    def test_dependency_and_size_limits(self):
        entry = "0x001 (NEEDED)  Shared library: [libc.so.6]\n"
        self.assertEqual(["libc.so.6"], contracts.check_needed(entry))
        for bad in ("", entry + entry.replace("libc", "libextra")):
            with self.assertRaises(ValueError):
                contracts.check_needed(bad)
        contracts.check_size(1572864)
        with self.assertRaises(ValueError):
            contracts.check_size(1572865)

    def test_shader_stamp_covers_source_includes_and_binary(self):
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            src, common = work / "sample.frag", work / "shared.h"
            src.write_text('#include "shared.h"\n', encoding="utf-8")
            common.write_text("first", encoding="utf-8")
            raw = shaders.format_header(src, b"\x01\x00\x00\x00", "code", "generator")

            def verify(header):
                return shaders.verify_other_compiler(src, header, "code", "generator", work)

            with patch.object(shaders.subprocess, "run") as validate:
                self.assertTrue(verify(raw))
                validate.assert_called_once()
                self.assertFalse(verify(raw.replace("SHA-256", "unknown")))
                self.assertFalse(verify(raw.replace("0x00000001", "0x00000002")))
                common.write_text("second", encoding="utf-8")
                self.assertFalse(verify(raw))

    def test_same_shader_compiler_requires_exact_bytes(self):
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            src, header = work / "sample.frag", work / "sample.h"
            src.write_text("void main() {}", encoding="utf-8")
            header.write_text(shaders.format_header(src, bytes(4), "code", "generator"), encoding="utf-8")
            args = SimpleNamespace(check=True, portable=True)
            with patch.object(shaders, "ROOT", work), patch("sys.stderr", new_callable=io.StringIO):
                with patch.object(shaders, "compile_spv", return_value=b"\x01\x00\x00\x00"):
                    self.assertFalse(shaders.process_shader(src, header, "code", "generator", args, work))

    def test_gallery_matrix_and_export(self):
        gallery.check_matrix(dict(passed=432, total=432, failed=0, failures=[]))
        with self.assertRaises(ValueError):
            gallery.check_matrix(dict(passed=431, total=431, failed=0, failures=[]))
        pdf = b"%PDF-1.4\n%%EOF\n"
        output = dict(requested=True, passed=True, bytes=len(pdf), vectorCommands=5, error="")
        gallery.check_pdf(output, pdf)
        for change in (dict(requested=False), dict(bytes=0), dict(vectorCommands=0)):
            with self.assertRaises(ValueError):
                gallery.check_pdf({**output, **change}, pdf)
        with self.assertRaises(ValueError):
            gallery.check_pdf(output, pdf.replace(b"EOF", b"END"))

    def test_partial_and_failed_sweeps(self):
        request = next(apex.requests())
        ok = dict(configsEvaluated=apex.BATCH, passed=True, failures=[], truncated=False)
        response = {"id": request["id"], "result": ok}
        apex.check_reply(request, response)
        for change in [dict(configsEvaluated=0), dict(truncated=True), dict(failures=[1]), dict(passed=False)]:
            with self.assertRaises(ValueError):
                apex.check_reply(request, dict(response, result={**ok, **change}))

    def test_api_compatibility(self):
        old = {"classes": {"Widget": {"methods": ["void accept()"], "signals": ["closed"]}},
               "enums": {"Level": {"values": ["A", "B"]}}}
        new = {"classes": {"Widget": {"methods": ["void accept()", "void cancel()"], "signals": ["closed"]}},
               "enums": {"Level": {"values": ["A", "B", "C"]}}}
        self.assertEqual(compat.compare(old, new), [])
        new["enums"]["Level"]["values"] = ["B", "A", "C"]
        new["classes"]["Widget"]["signals"].clear()
        new["classes"]["Widget"]["methods"][0] = "bool accept()"
        self.assertEqual(len(compat.compare(old, new)), 4)
        with self.assertRaises(KeyError):
            compat.compare(old, new, [{"published": ("classes", "Widget", "signals", "closed")}])

    def test_frame_budgets(self):
        warm = dict(iterations=25, p50_us=105, retainedHits=25, prims=60, allocations=0,
                    layoutPasses=0, primBytesCopied=96000, warmShapeMisses=0,
                    warmEllipsizeMisses=0, warmRasterizations=0)
        changed = dict(iterations=25, p50_us=400, retainedHits=0, prims=64, allocations=1900,
                       layoutPasses=25, primBytesCopied=200000, subtreeHits=8300)
        before = dict(mode="benchmark", benchmarks={frames.WARM: dict(
            iterations=25, p50_us=100, mutated_p50_us=500, prims=64)})

        def check(a, b):
            frames.compare([before], [dict(mode="benchmark", benchmarks={frames.WARM: a, frames.MUTATED: b})])

        check(warm, changed)
        for key, value in (("iterations", 24), ("allocations", 1), ("layoutPasses", 1),
                           ("retainedHits", 24), ("primBytesCopied", 96001), ("p50_us", 106)):
            with self.assertRaises(ValueError):
                check({**warm, key: value}, changed)
        for key, value in (("allocations", 1901), ("layoutPasses", 26), ("subtreeHits", 8299),
                           ("primBytesCopied", 300000), ("prims", 67), ("p50_us", 401),
                           ("p50_us", float("nan"))):
            with self.assertRaises(ValueError):
                check(warm, {**changed, key: value})

    def test_incremental_budget(self):
        benchmarks.require_savings("cached", 2, 10)
        for value in (0, 6, float("nan"), float("inf")):
            with self.assertRaises(ValueError):
                benchmarks.require_savings("cached", value, 10)

    def test_wrap_scaling(self):
        data = dict(softShort=dict(repeats=5000, iterations=25, p50_us=500),
                    softFull=dict(repeats=20000, iterations=25, p50_us=2000))
        benchmarks.check_wrap(data, "soft", 20000)
        for change in (dict(repeats=10000), dict(iterations=1), dict(p50_us=8000)):
            with self.assertRaises(ValueError):
                benchmarks.check_wrap(dict(data, softFull={**data["softFull"], **change}), "soft", 20000)

    def test_disabled_failed_and_optional_cases(self):
        for status in ("disabled", "notrun", "fail"):
            case = ET.Element("testcase", name="window", status=status)
            with self.assertRaises(ValueError):
                quality.skipped_case(case)
        case = ET.fromstring('<testcase name="window"><failure message="Failed"/></testcase>')
        with self.assertRaises(ValueError):
            quality.skipped_case(case)
        skipped = ET.fromstring('<testcase name="test_gpu_parity" status="notrun"><skipped/></testcase>')
        self.assertTrue(quality.skipped_case(skipped))
        with patch.object(sys, "platform", "linux"):
            for name in ("test_gpu_parity", "wayland_input", "wayland_decorations", "x11_decorations"):
                quality.check_skips({name}, False)
                with self.assertRaises(ValueError):
                    quality.check_skips({name}, True)

    def test_dbus_fd_is_required_only_on_linux(self):
        for profile in ("portable", "sanitize", "release"):
            self.assertIn("test_dbus_fd", quality.required_tests(profile, "linux", False))
        for platform in ("darwin", "win32"):
            self.assertNotIn("test_dbus_fd", quality.required_tests("portable", platform, False))

    def test_missing_and_skipped_tests(self):
        root = ET.Element("testsuite")
        with tempfile.TemporaryDirectory() as folder:
            report = Path(folder) / "results.xml"
            ET.ElementTree(root).write(report)
            with self.assertRaisesRegex(ValueError, "missing"):
                quality.check_results(report, "smoke", True)
            for name in quality.SMOKE:
                ET.SubElement(root, "testcase", name=name)
            ET.ElementTree(root).write(report)
            quality.check_results(report, "smoke", True)
            ET.SubElement(root[0], "skipped")
            ET.ElementTree(root).write(report)
            with self.assertRaisesRegex(ValueError, "skipped"):
                quality.check_results(report, "smoke", True)


if __name__ == "__main__":
    unittest.main()
