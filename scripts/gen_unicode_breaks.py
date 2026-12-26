#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Refresh Unicode 17 break tables from a local, unpacked UCD directory."""

import argparse
from pathlib import Path
import re

SOURCE = Path(__file__).resolve().parents[1] / "src/gfx/unicode_props.cpp"


def read(path, group=None):
    result = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        data = line.partition("#")[0].strip()
        if not data:
            continue
        fields = [s.strip() for s in data.split(";")]
        if group is not None and fields[1] != group:
            continue
        bounds = fields[0].split("..")
        points = range(int(bounds[0], 16), int(bounds[-1], 16) + 1)
        result.update(dict.fromkeys(points, fields[-1]))
    return result


def ranges(data):
    first, last, previous = -1, -1, None
    for cp, value in sorted(data.items()):
        if value != previous or cp != last + 1 or cp - first > 65535:
            if previous is not None:
                yield first, last, previous
            first = cp
        last, previous = cp, value
    if previous is not None:
        yield first, last, previous


def render(name, data, prefix=""):
    cells = [f"{{0x{a:04X}, 0x{b:04X}, {prefix}{v}}}," for a, b, v in ranges(data)]
    content = ["    " + " ".join(cells[i:i + 3]) for i in range(0, len(cells), 3)]
    return f"constexpr CompactRange {name}[]{{\n" + "\n".join(content) + "\n};"


def replace(source, name, data, prefix=""):
    pattern = rf"constexpr CompactRange {name}\[\]\{{.*?\n\}};"
    result, count = re.subn(pattern, render(name, data, prefix), source, flags=re.DOTALL)
    if count != 1:
        raise ValueError(name)
    return result


def categories(ucd, lb):
    gc = read(ucd / "extracted/DerivedGeneralCategory.txt")
    emoji = read(ucd / "emoji/emoji-data.txt", "Extended_Pictographic")
    flags = {c: "Initial" for c in gc if gc[c] == "Pi"}
    flags.update({c: "Final" for c in gc if gc[c] == "Pf"})
    flags.update({c: "Mark" for c in lb if lb[c] == "SA" and gc.get(c) in ("Mn", "Mc")})
    flags.update({c: "ReservedEmoji" for c in emoji if gc.get(c) == "Cn"})
    return flags


def indic(ucd):
    data = read(ucd / "DerivedCoreProperties.txt", "InCB")
    # Preserve Nuski's Gurmukhi and Kannada conjunct tailoring.
    for lower, upper in ((0xA15, 0xA28), (0xA2A, 0xA30), (0xA32, 0xA33), (0xA35, 0xA36),
                         (0xA38, 0xA39), (0xA59, 0xA5C), (0xA5E, 0xA5E), (0xC95, 0xCA8),
                         (0xCAA, 0xCB3), (0xCB5, 0xCB9), (0xCDE, 0xCDE)):
        data.update(dict.fromkeys(range(lower, upper + 1), "Consonant"))
    data[0xA4D] = data[0xCCD] = "Linker"
    return data


def generate(ucd):
    lb = read(ucd / "LineBreak.txt")
    # Existing desktop text wraps after middle dots. Hangul uses arithmetic.
    lb[0xB7] = "BA"
    data = {c: v for c, v in lb.items() if c >= 128 and v not in {"H2", "H3", "XX"}}
    width = read(ucd / "EastAsianWidth.txt")
    wide = {c: "true" for c, v in width.items() if v in ("F", "W")}
    source = replace(SOURCE.read_text(), "lb_ranges", data, "LB::")
    source = replace(source, "eaw_ranges", wide)
    source = replace(source, "incb_ranges", indic(ucd), "IC::")
    return replace(source, "break_categories", categories(ucd, lb), "detail::BreakCategory::")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ucd", type=Path)
    SOURCE.write_text(generate(parser.parse_args().ucd), encoding="utf-8")
