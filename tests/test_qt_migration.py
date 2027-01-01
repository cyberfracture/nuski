# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Synthetic Designer files, staged artifacts and Linux mapping snapshots."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import qt_migration as migration

FORM = """<ui version="4.0">
  <class>Sketch</class>
  <widget class="QMainWindow" name="window">
    <widget class="QMenuBar" name="bar">
      <widget class="QMenu" name="drawing">
        <property name="title"><string>&amp;Drawing</string></property>
        <widget class="QMenu" name="shape"><addaction name="square"/></widget>
        <addaction name="reset"/><addaction name="separator"/><addaction name="shape"/>
      </widget>
      <addaction name="drawing"/>
    </widget>
    <widget class="QToolBar" name="tools">
      <addaction name="square"/><addaction name="reset"/>
    </widget>
    <widget class="QPushButton" name="apply">
      <property name="shortcut"><string>Alt+A</string></property>
    </widget>
    <widget class="QListWidget" name="palette">
      <item><property name="text"><string>Amber</string></property></item>
    </widget>
    <action name="square">
      <property name="text"><string>Square</string></property>
      <property name="toolTip"><string>Draw a square</string></property>
      <property name="shortcut"><string>Ctrl+S</string></property>
    </action>
    <action name="reset"/>
  </widget>
  <connections>
    <connection><sender>apply</sender><signal>clicked()</signal>
      <receiver>window</receiver><slot>save()</slot></connection>
  </connections>
  <slots><signal>saved()</signal><slot>save()</slot></slots>
</ui>"""


class Fixture(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def write(self, path, data):
        dest = self.root / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(data, encoding="utf-8")
        return dest

    def cli(self, *args):
        return subprocess.run(
            [sys.executable, migration.__file__, *args], capture_output=True, text=True, check=False
        )


class DesignerTests(Fixture):
    def test_portable_inventory(self):
        self.write("dialogs/main.ui", FORM)
        output = self.cli("inventory", self.root)
        self.assertEqual(output.returncode, 0, output.stderr)
        self.assertEqual(output.stdout, self.cli("inventory", self.root).stdout)
        self.assertNotIn(str(self.root), output.stdout)
        report = json.loads(output.stdout)
        self.assertEqual(report, migration.inventory(self.root))
        form = report["forms"]["dialogs/main.ui"]
        self.assertEqual(form["actions"], ["reset", "square"])
        self.assertEqual(form["widget_ids"]["apply"], "QPushButton")
        self.assertEqual(form["toolbars"], {"tools": ["square", "reset"]})
        self.assertEqual(form["shortcuts"], {"apply": "Alt+A", "square": "Ctrl+S"})
        self.assertEqual(form["action_properties"]["square"]["toolTip"], "Draw a square")
        self.assertEqual(form["item_text"]["palette"], ["Amber"])
        self.assertEqual(form["signals"], ["saved()"])
        self.assertEqual(form["slots"], ["save()"])
        self.assertEqual(
            form["connections"], [dict(sender="apply", signal="clicked()", receiver="window", slot="save()")]
        )
        (menu,) = migration.menu_tree(form, "bar")
        self.assertEqual(menu["title"], "&Drawing")
        self.assertEqual(menu["items"][1], {})
        self.assertEqual(menu["items"][2]["items"], [{"id": "square", "title": "Square"}])

    def test_comparison(self):
        self.write("old/dialog.ui", FORM)
        self.write(
            "new/dialog.ui",
            FORM.replace("Ctrl+S", "Ctrl+P")
            .replace("Square", "Box")
            .replace("reset", "clear")
            .replace("save()", "print()"),
        )
        self.write("new/layer.ui", FORM)
        left = self.root / "old"
        right = self.root / "new"
        saved = self.write("inventory.json", self.cli("inventory", left).stdout)
        delta = self.cli("compare", saved, right)
        self.assertEqual(delta.returncode, 0, delta.stderr)
        self.assertEqual(delta.stdout, self.cli("compare", left, right).stdout)
        changes = json.loads(delta.stdout)
        self.assertEqual(changes["forms"], dict(added=["layer.ui"], removed=[], changed=["dialog.ui"]))
        self.assertEqual(changes["actions"]["removed"], ["dialog.ui/reset"])
        self.assertEqual(changes["actions"]["changed"], ["dialog.ui/square"])
        self.assertEqual(changes["shortcuts"]["changed"], ["dialog.ui/square"])
        self.assertEqual(changes["menus"]["changed"], ["dialog.ui/drawing"])
        self.assertEqual(changes["toolbars"]["changed"], ["dialog.ui/tools"])
        self.assertEqual(
            changes["connections"]["removed"], [["dialog.ui", "apply", "clicked()", "window", "save()"]]
        )

    def test_malformed_inputs(self):
        self.assertNotEqual(self.cli("inventory", self.root).returncode, 0)
        malformed = [
            "<ui>",
            "<other><class>X</class></other>",
            FORM.replace("reset", "square"),
            FORM.replace('class="QMenu"', ""),
            FORM.replace("<receiver>window</receiver>", ""),
        ]
        for data in malformed:
            self.write("forms/bad.ui", data)
            with self.assertRaisesRegex(migration.MigrationError, "forms/bad.ui"):
                migration.inventory(self.root)

    def test_unresolved_and_cyclic_references(self):
        for key in ("absent", "drawing"):
            self.write("test.ui", FORM.replace('<addaction name="shape"', f'<addaction name="{key}"'))
            form = migration.inventory(self.root)["forms"]["test.ui"]
            with self.assertRaises(migration.MigrationError):
                migration.menu_tree(form, "bar")


class InstalledTests(Fixture):
    def setUp(self):
        super().setUp()
        self.prefix = self.root / "stage"
        self.binary = self.write("stage/bin/editor", "\x7fELF")
        self.runner = mock.patch.object(migration.subprocess, "run")
        self.run_ldd = self.runner.start()
        self.addCleanup(self.runner.stop)
        self.answer("libc.so.6 => /lib/libc.so.6 (0x00)")

    def answer(self, output, status=0):
        self.run_ldd.return_value = subprocess.CompletedProcess([], status, output, "")

    def test_all_elf_files(self):
        self.write("stage/lib/plugin.so", "\x7fELF")
        self.write("stage/share/icon.svg", "icon")
        report = migration.verify_install(self.prefix)
        self.assertEqual(report["elf_files"], {"bin/editor": ["libc.so.6"], "lib/plugin.so": ["libc.so.6"]})
        self.assertEqual(self.run_ldd.call_count, 2)
        for output in [
            "libQt6Core.so => /lib/libQt6Core.so",
            "libextra.so => not found",
            "statically linked",
            "",
        ]:
            self.answer(output)
            with self.assertRaises(migration.MigrationError):
                migration.verify_install(self.prefix)
        self.answer("ldd failed", 1)
        with self.assertRaises(migration.MigrationError):
            migration.verify_install(self.prefix)

    def test_bundled_assets_and_links(self):
        for name in ("designer.ui", "panel.qml", "Qt6Core.dll", "PySide6/runtime", "libQt5Widgets.so.5"):
            path = self.write("stage/share/" + name, "fixture")
            with self.assertRaises(migration.MigrationError):
                migration.verify_install(self.prefix)
            path.unlink()
            if name.startswith("PySide"):
                path.parent.rmdir()
        self.binary.unlink()
        with self.assertRaisesRegex(migration.MigrationError, "no installed ELF"):
            migration.verify_install(self.prefix)
        if sys.platform == "linux":
            self.binary.symlink_to(self.write("outside", "fixture"))
            with self.assertRaisesRegex(migration.MigrationError, "outside installation"):
                migration.verify_install(self.prefix)

    @unittest.skipUnless(sys.platform == "linux", "Linux executable link")
    def test_running_executable_must_match_install(self):
        self.write("8/maps", "0040-0050 r-xp 0 0:0 1 /lib/libc.so.6")
        self.write("8/task/8/children", "")
        executable = self.root / "8/exe"
        executable.symlink_to(self.binary)
        report = migration.verify_install(self.prefix, pid=8, proc=self.root)
        self.assertEqual(report["processes"][8], ["libc.so.6"])
        executable.unlink()
        executable.symlink_to(self.write("other", "fixture"))
        with self.assertRaisesRegex(migration.MigrationError, "installed executable"):
            migration.verify_install(self.prefix, pid=8, proc=self.root)

    def test_live_descendants(self):
        for pid in (40, 41, 42):
            self.write(f"{pid}/maps", "0040-0050 r-xp 0 0:0 1 /lib/libc.so.6\n")
            self.write(f"{pid}/task/{pid}/children", "")
        self.write("40/task/99/children", "41")
        self.write("41/task/41/children", "42")
        report = migration.verify_process(40, proc=self.root)
        self.assertEqual(report, {40: ["libc.so.6"], 41: ["libc.so.6"], 42: ["libc.so.6"]})
        with self.assertRaisesRegex(migration.MigrationError, "unexpected child"):
            migration.verify_process(40, proc=self.root, no_children=True)
        for value in ("libQt6Gui.so.6", "PyQt5/QtCore.abi3.so", "PySide6/QtWidgets.abi3.so"):
            self.write("42/maps", "0040-0050 r-xp 0 0:0 1 /libs/" + value)
            with self.assertRaisesRegex(migration.MigrationError, "PID 42"):
                migration.verify_process(40, proc=self.root)
        (self.root / "42/maps").unlink()
        with self.assertRaises(FileNotFoundError):
            migration.verify_process(40, proc=self.root)


if __name__ == "__main__":
    unittest.main()
