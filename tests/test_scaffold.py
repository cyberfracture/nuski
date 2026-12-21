#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Regression tests for the copy-based Nuski scaffolder and its C++ templates."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "nuski_scaffold.py"
CXX = os.environ.get("CXX", "c++")


def run_scaffold(*args) -> subprocess.CompletedProcess:
    command = [sys.executable, str(SCRIPT), *map(str, args)]
    return subprocess.run(command, capture_output=True, text=True, check=False)


def compile_command(source: Path) -> list[str]:
    compiler = CXX
    if os.name == "nt" and compiler == "c++" and shutil.which("c++") is None and shutil.which("cl"):
        compiler = "cl"
    if Path(compiler).stem.lower() == "cl":
        return [
            compiler,
            "/nologo",
            "/std:c++20",
            "/Zs",
            "/W4",
            "/utf-8",
            "/permissive-",
            "/EHsc",
            f"/I{ROOT / 'include'}",
            str(source),
        ]
    return [
        compiler,
        "-std=c++20",
        "-fsyntax-only",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        f"-I{ROOT / 'include'}",
        str(source),
    ]


class ScaffoldTests(unittest.TestCase):
    def scaffold_payload(self, result: subprocess.CompletedProcess) -> dict:
        self.assertEqual(0, result.returncode, result.stderr)
        return json.loads(result.stdout)

    def assert_syntax_clean(self, source: Path) -> None:
        self.assertTrue(source.is_file(), f"missing generated source: {source}")
        result = subprocess.run(compile_command(source), capture_output=True, text=True, check=False)
        self.assertEqual("", result.stderr)
        self.assertEqual(0, result.returncode)

    def test_new_app_generation_and_compile(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "demo_app"
            payload = self.scaffold_payload(run_scaffold("new-app", "demo_app", "--out", target))
            self.assertEqual(["CMakeLists.txt", "main.cpp"], payload["files"])
            self.assertEqual({"CMakeLists.txt", "main.cpp"}, {path.name for path in target.iterdir()})
            cmake = (target / "CMakeLists.txt").read_text(encoding="utf-8")
            main = (target / "main.cpp").read_text(encoding="utf-8")
            self.assertIn("SPDX-License-Identifier: MIT-0", cmake)
            self.assertIn("SPDX-License-Identifier: MIT-0", main)
            self.assertEqual("MIT-0", payload["license"]["template"])
            self.assertEqual("GPL-3.0-only OR LicenseRef-Nuski-Commercial", payload["license"]["framework"])
            self.assertIn("project(demo_app", cmake)
            self.assertIn('config.title = "demo_app";', main)
            self.assertNotIn("__APP_NAME__", cmake + main)
            self.assertNotIn("__APP_TARGET__", cmake + main)
            self.assertNotIn("__WIDGET_", cmake + main)
            self.assert_syntax_clean(target / "main.cpp")

    def test_new_app_refuses_overwrite_without_force(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "demo_app"
            target.mkdir()
            keep = target / "keep.txt"
            keep.write_text("do not delete\n", encoding="utf-8")
            binary = target / "binary.bin"
            binary.write_bytes(b"\xff\xfe")

            refused = run_scaffold("new-app", "demo_app", "--out", target)
            self.assertNotEqual(0, refused.returncode)
            self.assertIn("not empty", refused.stderr)
            self.assertEqual("do not delete\n", keep.read_text(encoding="utf-8"))
            self.assertEqual(b"\xff\xfe", binary.read_bytes())

            forced = run_scaffold("new-app", "demo_app", "--out", target, "--force")
            payload = self.scaffold_payload(forced)
            self.assertEqual(["CMakeLists.txt", "main.cpp"], payload["files"])
            self.assertEqual("do not delete\n", keep.read_text(encoding="utf-8"))
            self.assertEqual(b"\xff\xfe", binary.read_bytes())
            self.assertTrue((target / "main.cpp").is_file())
            self.assertFalse((target / "widget_template.h").exists())
            self.assertFalse((target / "widget_template.cpp").exists())

    def test_new_app_rejects_invalid_names(self) -> None:
        invalid_names = ("", "../bad", "bad/name", "bad name", "1bad", "int", "bad__name")
        with tempfile.TemporaryDirectory() as temporary:
            for index, name in enumerate(invalid_names):
                with self.subTest(name=name):
                    target = Path(temporary) / f"target_{index}"
                    result = run_scaffold("new-app", name, "--out", target)
                    self.assertNotEqual(0, result.returncode)
                    self.assertFalse(target.exists())

    def test_new_widget_generation_and_compile(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "widgets"
            payload = self.scaffold_payload(run_scaffold("new-widget", "CounterCard", "--out", target))
            self.assertEqual({"counter_card.cpp", "counter_card.h"}, set(payload["files"]))
            header = (target / "counter_card.h").read_text(encoding="utf-8")
            source_path = target / "counter_card.cpp"
            source = source_path.read_text(encoding="utf-8")
            self.assertIn("SPDX-License-Identifier: MIT-0", header)
            self.assertIn("SPDX-License-Identifier: MIT-0", source)
            self.assertEqual("MIT-0", payload["license"]["template"])
            self.assertIn("class CounterCard", header)
            self.assertIn('#include "counter_card.h"', source)
            self.assertIn('semanticId = "counter_card";', source)
            self.assertNotIn("__WIDGET_CLASS__", header + source)
            self.assertNotIn("__WIDGET_HEADER__", header + source)
            self.assertNotIn("__WIDGET_SNAKE__", header + source)
            self.assert_syntax_clean(source_path)

    def test_new_widget_collision_refusal_and_force_overwrite(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "widgets"
            target.mkdir()
            header = target / "counter_card.h"
            source = target / "counter_card.cpp"
            header.write_text("pre-existing header\n", encoding="utf-8")
            source.write_text("pre-existing source\n", encoding="utf-8")

            refused = run_scaffold("new-widget", "CounterCard", "--out", target)
            self.assertNotEqual(0, refused.returncode)
            self.assertIn("already exist", refused.stderr)
            self.assertEqual("pre-existing header\n", header.read_text(encoding="utf-8"))
            self.assertEqual("pre-existing source\n", source.read_text(encoding="utf-8"))

            forced = run_scaffold("new-widget", "CounterCard", "--out", target, "--force")
            payload = self.scaffold_payload(forced)
            self.assertEqual(["counter_card.cpp", "counter_card.h"], payload["files"])
            self.assertIn("class CounterCard", header.read_text(encoding="utf-8"))
            self.assertIn('semanticId = "counter_card";', source.read_text(encoding="utf-8"))
            self.assertNotIn("pre-existing", header.read_text(encoding="utf-8"))
            self.assertNotIn("pre-existing", source.read_text(encoding="utf-8"))

    def test_new_widget_rejects_invalid_identifiers(self) -> None:
        invalid_names = ("", "counterCard", "Counter_Card", "9Card", "bad/name", "Counter Card")
        with tempfile.TemporaryDirectory() as temporary:
            for index, name in enumerate(invalid_names):
                with self.subTest(name=name):
                    target = Path(temporary) / f"target_{index}"
                    result = run_scaffold("new-widget", name, "--out", target)
                    self.assertNotEqual(0, result.returncode)
                    self.assertFalse(target.exists())


if __name__ == "__main__":
    unittest.main()
