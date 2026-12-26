#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Exercise the pinned Unicode 17.0.0 tests and reject any failure."""

import argparse
import gzip
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1] / "tests/fixtures/unicode"
FILES = {"bidi": "BidiCharacterTest", "line": "LineBreakTest", "grapheme": "GraphemeBreakTest"}


def encode_breaks(line):
    text = bytearray()
    offsets = []
    for part in line.split():
        if part == "÷":
            offsets.append(len(text))
        elif part != "×":
            text.extend(chr(int(part, 16)).encode())
    return " ".join(map(str, text)) + ";" + " ".join(map(str, offsets))


def cases(suite):
    with gzip.open(ROOT / (FILES[suite] + ".txt.gz"), "rt", encoding="utf-8") as source:
        for number, line in enumerate(source, 1):
            data = line.partition("#")[0].strip()
            if data:
                yield number, data if suite == "bidi" else encode_breaks(data)


def run(binary, suite):
    rows = list(cases(suite))
    payload = "".join(data + "\n" for _, data in rows)
    result = subprocess.run([binary, suite], input=payload.encode(), stdout=subprocess.PIPE, check=True)
    lines = result.stdout.decode().splitlines()
    if lines.pop() != f"total {len(rows)}":
        raise ValueError("Incomplete Unicode test run")
    return len(rows), {rows[int(i) - 1][0] for i in lines}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary")
    parser.add_argument("suite", choices=FILES)
    args = parser.parse_args()
    total, failures = run(args.binary, args.suite)
    expected = {"bidi": 91707, "line": 19338, "grapheme": 766}
    print(f"{args.suite} passed {total - len(failures)}/{total}")
    if failures:
        print("Failures at UCD lines", sorted(failures)[:20])
    if total != expected[args.suite]:
        print("Incorrect number of test vectors")
        return 1
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
