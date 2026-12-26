#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Guard the public source declarations published with Nuski v0.2.2."""

import gzip
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / "tests/fixtures/nuski-v0.2.2.json.gz"
CHANGES = ROOT / "tests/fixtures/api-reviewed.json"
CURRENT = ROOT / "docs/nuski_api_spec.json"
GROUPS = ("classes", "structs", "functions", "aliases", "concepts", "enums")


def entries(group, record):
    for member, value in record.items():
        if not isinstance(value, list):
            yield member, value
            continue
        ordered = member in ("values", "bases") or (group == "structs" and member == "fields")
        for index, item in enumerate(value):
            key = f"{member}[{index}]" if ordered else member
            yield key, json.dumps(item, sort_keys=True) if isinstance(item, dict) else item


def declarations(spec):
    result = set()
    for group in GROUPS:
        for symbol, record in spec.get(group, {}).items():
            result.add((group, symbol, "symbol", symbol))
            for key, value in entries(group, record):
                result.add((group, symbol, key, value))
    return result


def compare(released, current, reviewed=()):
    old, new = declarations(released), declarations(current)
    missing = old - new
    for pair in reviewed:
        if tuple(pair["replacement"]) in new:
            missing.discard(tuple(pair["published"]))
    return sorted(missing)


def main():
    released = json.loads(gzip.decompress(BASE.read_bytes()))
    reviewed = json.loads(CHANGES.read_bytes())
    issues = compare(released, json.loads(CURRENT.read_bytes()), reviewed)
    for group, symbol, field, before in issues:
        print(f"Removed or changed {group} {symbol} {field} — {before}", file=sys.stderr)
    print(f"Public API compared with v0.2.2, {len(issues)} unreviewed changes")
    return int(bool(issues))


if __name__ == "__main__":
    raise SystemExit(main())
