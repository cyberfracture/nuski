#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Guard the public source declarations from each supported Nuski release."""

import argparse
import gzip
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "tests/fixtures"
BASELINES = {"v0.2.2": "api-reviewed.json", "v0.3.0": "api-reviewed-v0.3.0.json",
             "v0.4.0": "api-reviewed-v0.4.0.json", "v0.4.1": "api-reviewed-v0.4.1.json",
             "v0.5.0": "api-reviewed-v0.5.0.json", "v0.6.0": "api-reviewed-v0.6.0.json",
             "v0.7.0": "api-reviewed-v0.7.0.json"}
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
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exact", choices=BASELINES, help="Require the same public API for a patch release")
    args = parser.parse_args()
    current = json.loads(CURRENT.read_bytes())
    failed = False
    if args.exact:
        reference = FIXTURES / f"nuski-{args.exact}.json.gz"
        if gzip.decompress(reference.read_bytes()) != CURRENT.read_bytes():
            print(f"Expected the exact {args.exact} API specification", file=sys.stderr)
            failed = True
    for version in BASELINES:
        issues = compare_baseline(version, current)
        for group, symbol, field, before in issues:
            print(f"{version} changed {group} {symbol} {field} — {before}", file=sys.stderr)
        print(f"Public API compared with {version}, {len(issues)} unreviewed changes")
        failed |= bool(issues)
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
