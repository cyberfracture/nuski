#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Inventory Qt Designer forms, compare releases and check trusted Linux installations."""

from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import xml.etree.ElementTree as ET


class MigrationError(ValueError):
    """An ambiguous form, incomplete check or remaining Qt dependency."""


def _property(node, key):
    return node.findtext(f"property[@name='{key}']/string", "").strip()


def _required(node, key):
    value = node.get(key, "").strip()
    if not value:
        raise MigrationError(f"{node.tag} without {key}")
    return value


def _index(ui, kind):
    nodes = {}
    for node in ui.iter(kind):
        key = _required(node, "name")
        if key in nodes:
            raise MigrationError(f"duplicate {kind} ID {key!r}")
        nodes[key] = node
    return dict(sorted(nodes.items()))


def _order(node):
    return [
        "" if name == "separator" else name
        for name in (_required(item, "name") for item in node.findall("addaction"))
    ]


def _surfaces(widgets):
    result = {"menubars": {}, "menus": {}, "toolbars": {}, "item_text": {}}
    for name, widget in widgets.items():
        kind = widget.get("class")
        if kind == "QMenuBar":
            result["menubars"][name] = _order(widget)
        elif kind == "QMenu":
            result["menus"][name] = {"title": _property(widget, "title"), "items": _order(widget)}
        elif kind == "QToolBar":
            result["toolbars"][name] = _order(widget)
        items = [_property(item, "text") for item in widget.findall("item")]
        if items:
            result["item_text"][name] = items
    return result


def _connection(node):
    fields = {key: node.findtext(key, "").strip() for key in ("sender", "signal", "receiver", "slot")}
    if not all(fields.values()):
        raise MigrationError("incomplete connection")
    return fields


def _signals(ui):
    return {
        "connections": [_connection(node) for node in ui.findall("connections/connection")],
        "signals": sorted(node.text.strip() for node in ui.findall("slots/signal") if node.text),
        "slots": sorted(node.text.strip() for node in ui.findall("slots/slot") if node.text),
    }


def _describe(ui):
    name = ui.findtext("class", "").strip()
    if ui.tag != "ui" or not name:
        raise MigrationError("expected a ui element with a top-level class")
    widgets, actions = _index(ui, "widget"), _index(ui, "action")
    if overlap := widgets.keys() & actions.keys():
        raise MigrationError(f"ambiguous widget/action IDs {sorted(overlap)}")
    classes = {key: _required(node, "class") for key, node in widgets.items()}
    properties = {
        key: {prop: _property(node, prop) for prop in ("text", "toolTip")} for key, node in actions.items()
    }
    shortcuts = {
        key: text for key, node in (widgets | actions).items() if (text := _property(node, "shortcut"))
    }
    return {
        "class": name,
        "widgets": dict(sorted(Counter(classes.values()).items())),
        "widget_ids": classes,
        "actions": sorted(actions),
        "action_properties": properties,
        "shortcuts": shortcuts,
        **_signals(ui),
        **_surfaces(widgets),
    }


def read_form(path: Path, relative: str | None = None) -> dict:
    """Read one Designer file. Keep literal text and the original menu/toolbar order."""
    path = Path(path)
    try:
        data = path.read_bytes()
        form = _describe(ET.fromstring(data))
    except (ET.ParseError, MigrationError, OSError) as error:
        raise MigrationError(f"malformed form {relative or path.name}: {error}") from error
    form["sha256"] = hashlib.sha256(data).hexdigest()
    return form


def inventory(root: Path, pattern: str = "**/*.ui") -> dict:
    """Key forms by source-relative path and objects by Designer name."""
    root = Path(root)
    forms = {}
    for path in sorted(root.glob(pattern)):
        relative = path.relative_to(root).as_posix()
        forms[relative] = read_form(path, relative)
    if not forms:
        raise MigrationError(f"no .ui forms found matching {pattern}")
    return {"forms": forms}


def menu_tree(form: dict, bar: str) -> list:
    """Expand the named menu bar, rejecting unresolved IDs and cyclic submenus."""

    def expand(key, parents):
        if not key:
            return {}
        if key in parents:
            raise MigrationError(f"cyclic menu reference {key!r}")
        if key in form["menus"]:
            section = form["menus"][key]
            entries = [expand(child, parents | {key}) for child in section["items"]]
            return {"id": key, "title": section["title"], "items": entries}
        if key not in form["action_properties"]:
            raise MigrationError(f"unresolved menu action {key!r}")
        return {"id": key, "title": form["action_properties"][key]["text"]}

    if bar not in form["menubars"]:
        raise MigrationError(f"missing menu bar {bar!r}")
    return [expand(key, set()) for key in form["menubars"][bar]]


def _changes(before, after):
    old, new = set(before), set(after)
    return {
        "added": sorted(new - old),
        "removed": sorted(old - new),
        "changed": sorted(key for key in old & new if before[key] != after[key]),
    }


def _objects(forms, field):
    result = {}
    for path, form in forms.items():
        if field == "actions":
            properties = form.get("action_properties", {})
            items = {name: properties.get(name) for name in form["actions"]}
        elif field in ("signals", "slots"):
            items = dict.fromkeys(form.get(field, ()))
        else:
            items = form.get(field, {})
        for name, value in items.items():
            result[f"{path}/{name}"] = value
    return result


def _connections(forms):
    return Counter(
        (path, item["sender"], item["signal"], item["receiver"], item["slot"])
        for path, form in forms.items()
        for item in form.get("connections", ())
    )


def compare(before: dict, after: dict) -> dict:
    """Compare two inventories, preserving duplicate connections and ordered menu edits."""
    left, right = before["forms"], after["forms"]
    result = {"forms": _changes(left, right)}
    for field in (
        "actions",
        "widget_ids",
        "menubars",
        "menus",
        "toolbars",
        "shortcuts",
        "item_text",
        "signals",
        "slots",
    ):
        result[field] = _changes(_objects(left, field), _objects(right, field))
    old, new = _connections(left), _connections(right)
    result["connections"] = {
        "added": [list(key) for key in sorted((new - old).elements())],
        "removed": [list(key) for key in sorted((old - new).elements())],
    }
    return result


_QT = re.compile(
    r"(?:^|[/\s])(?:libqt(?:\d+|core|gui|network|widgets)|qt\d+[^/\s]*\.dll|"
    r"(?:lib)?(?:pyqt|pyside|shiboken)\d*\b|qt\w*\.framework\b|qt\.conf\b)",
    re.I,
)


def _check_names(text, location):
    if match := _QT.search(text):
        raise MigrationError(f"Qt component {match[0].strip()!r} in {location}")


def linked_libraries(binary: Path, *, env=None) -> str:
    """Run ldd on a trusted build artifact. Fail if resolution is incomplete."""
    binary = Path(binary).resolve(strict=True)
    environment = dict(os.environ if env is None else env, LC_ALL="C")
    result = subprocess.run(["ldd", binary], capture_output=True, text=True, env=environment, timeout=15)
    output = result.stdout + result.stderr
    if result.returncode or "not found" in output or ".so" not in result.stdout:
        raise MigrationError(f"ldd could not resolve {binary.name}: {output.strip()}")
    _check_names(output, binary.name)
    return result.stdout


def _children(process):
    tasks = list((process / "task").iterdir())
    if not tasks:
        raise MigrationError(f"no tasks for PID {process.name}")
    for task in tasks:
        try:
            children = (task / "children").read_text(encoding="ascii")
        except FileNotFoundError:
            if task.exists():
                raise
            continue  # A thread exited during sampling.
        yield from map(int, children.split())


def verify_process(pid: int, *, no_children=False, proc=Path("/proc")) -> dict:
    """Sample Linux file mappings for a running application and all live descendants."""
    if pid <= 0:
        raise MigrationError("expected a positive PID")
    pending, result = [pid], {}
    while pending:
        current = pending.pop()
        if current in result:
            continue
        process = proc / str(current)
        maps = (process / "maps").read_text(encoding="utf-8", errors="replace")
        if not maps.strip():
            raise MigrationError(f"empty mappings for PID {current}")
        _check_names(maps, f"PID {current}")
        result[current] = sorted(set(re.findall(r"/([^/\n]+\.so(?:\.[0-9]+)*)\b", maps)))
        children = set(_children(process))
        if children and no_children:
            raise MigrationError(f"unexpected child of PID {current}")
        pending.extend(children)
    return result


def _artifacts(prefix):
    for path in sorted(prefix.rglob("*")):
        name = path.relative_to(prefix).as_posix()
        _check_names(name, "installed files")
        if path.suffix.lower() in {".ui", ".qml"}:
            raise MigrationError(f"Qt asset in installation: {name}")
        if path.is_symlink():
            if not path.resolve(strict=True).is_relative_to(prefix):
                raise MigrationError(f"link outside installation: {name}")
        elif path.is_file():
            with path.open("rb") as data:
                if data.read(4) == b"\x7fELF":
                    yield name, path


def verify_install(prefix: Path, *, pid=None, no_children=False, proc=Path("/proc")) -> dict:
    """Check every ELF file in a trusted private staging prefix, optionally with a live PID."""
    prefix = Path(prefix).resolve(strict=True)
    binaries = {}
    for name, path in _artifacts(prefix):
        output = linked_libraries(path)
        binaries[name] = sorted(line.split()[0] for line in output.splitlines() if line.strip())
    if not binaries:
        raise MigrationError("no installed ELF files to verify")
    report = {"elf_files": binaries}
    if pid is not None:
        exe = (proc / str(pid) / "exe").resolve(strict=True)
        if not exe.is_relative_to(prefix) or exe.relative_to(prefix).as_posix() not in binaries:
            raise MigrationError(f"PID {pid} does not run an installed executable")
        report["processes"] = verify_process(pid, no_children=no_children, proc=proc)
    elif no_children:
        raise MigrationError("--no-children requires --pid")
    return report


def _load(path):
    if path.is_dir():
        return inventory(path)
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict) or not isinstance(data.get("forms"), dict):
        raise MigrationError(f"expected an inventory in {path}")
    if not data["forms"] or not all(isinstance(item, dict) for item in data["forms"].values()):
        raise MigrationError(f"missing or invalid forms in {path}")
    return data


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    scan = commands.add_parser("inventory", help="inventory Designer files under a source tree")
    scan.add_argument("root", type=Path)
    diff = commands.add_parser("compare", help="compare two trees or saved inventories")
    diff.add_argument("before", type=Path)
    diff.add_argument("after", type=Path)
    check = commands.add_parser("verify", help="check a trusted staged Linux tree with ldd")
    check.add_argument("prefix", type=Path)
    check.add_argument("--pid", type=int, help="also inspect the running executable and its descendants")
    check.add_argument("--no-children", action="store_true", help="require a single process")
    args = parser.parse_args(argv)
    try:
        if args.command == "inventory":
            result = inventory(args.root)
        elif args.command == "compare":
            result = compare(_load(args.before), _load(args.after))
        else:
            result = verify_install(args.prefix, pid=args.pid, no_children=args.no_children)
    except (ValueError, KeyError, TypeError, OSError, subprocess.SubprocessError) as error:
        print(f"qt_migration: {error}", file=sys.stderr)
        return 1
    print(json.dumps(result, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
