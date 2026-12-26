#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Guard the public source declarations from each supported Nuski release."""

import gzip
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "tests/fixtures"
BASELINES = {"v0.2.2": "api-reviewed.json", "v0.3.0": "api-reviewed-v0.3.0.json"}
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


def compare_baseline(version, current):
    published = FIXTURES / f"nuski-{version}.json.gz"
    released = json.loads(gzip.decompress(published.read_bytes()))
    reviewed = json.loads((FIXTURES / BASELINES[version]).read_bytes())
    return compare(released, current, reviewed)


def main():
    current = json.loads(CURRENT.read_bytes())
    failed = False
    for version in BASELINES:
        issues = compare_baseline(version, current)
        for group, symbol, field, before in issues:
            print(f"{version} changed {group} {symbol} {field} — {before}", file=sys.stderr)
        print(f"Public API compared with {version}, {len(issues)} unreviewed changes")
        failed |= bool(issues)
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
