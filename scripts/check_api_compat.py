#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Guard the public source declarations from each supported Nuski release."""

import argparse
import gzip
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "tests/fixtures"
BASELINES = {"v0.2.2": "api-reviewed.json", "v0.3.0": "api-reviewed-v0.3.0.json",
             "v0.4.0": "api-reviewed-v0.4.0.json", "v0.4.1": "api-reviewed-v0.4.1.json",
             "v0.5.0": "api-reviewed-v0.5.0.json", "v0.6.0": "api-reviewed-v0.6.0.json",
             "v0.7.0": "api-reviewed-v0.7.0.json",
             "v0.8.0": "api-reviewed-v0.8.0.json",
             "v0.9.0": "api-reviewed-v0.9.0.json",
             "v1.0.0": "api-reviewed-v1.0.0.json",
             "v1.1.0": "api-reviewed-v1.1.0.json",
             "v1.2.0": "api-reviewed-v1.2.0.json",
             "v1.3.0": "api-reviewed-v1.3.0.json",
             "v1.4.0": "api-reviewed-v1.4.0.json"}
CURRENT = ROOT / "docs/nuski_api_spec.json"
GROUPS = ("classes", "structs", "functions", "aliases", "concepts", "enums")


def entries(group, record):
    for member, value in record.items():
        if member in ("deprecated", "methodMetadata", "overloadMetadata"):
            continue
        if not isinstance(value, list):
            yield member, value
            continue
        ordered = member in ("values", "bases") or (group == "structs" and member == "fields")
        for index, item in enumerate(value):
            key = f"{member}[{index}]" if ordered else member
            yield key, json.dumps(item, sort_keys=True) if isinstance(item, dict) else item


def declarations(spec):
    result = {("modules", mod, "module", mod) for mod in spec.get("modules", [])}
    for group in GROUPS:
        for symbol, record in spec.get(group, {}).items():
            result.add((group, symbol, "symbol", symbol))
            for key, value in entries(group, record):
                result.add((group, symbol, key, value))
    return result


def added_pure_virtuals(released, current):
    old = released.get("classes", {})
    new = current.get("classes", {})
    for symbol in old.keys() & new.keys():
        added = set(new[symbol].get("methods", [])) - set(old[symbol].get("methods", []))
        for method in added:
            if re.search(r"=\s*0\s*$", method):
                yield "classes", symbol, "added_pure_virtual", method


def compare(released, current, reviewed=()):
    old, new = declarations(released), declarations(current)
    issues = old - new
    issues.update(added_pure_virtuals(released, current))
    for pair in reviewed:
        if tuple(pair["replacement"]) in new:
            issues.discard(tuple(pair["published"]))
    return sorted(issues)


def validate_exception(entry, label):
    if not isinstance(entry, dict):
        raise ValueError(f"{label} must be an object")
    for key in ("published", "replacement"):
        value = entry.get(key)
        if not isinstance(value, (list, tuple)) or not value:
            raise ValueError(f"{label} requires a non-empty declaration for {key}")
    if entry.get("category") not in ("security", "platform", "correctness"):
        raise ValueError(f"{label} has invalid category")
    for key in ("governanceRef", "migrationDoc"):
        value = entry.get(key)
        if not isinstance(value, str) or not value.strip():
            raise ValueError(f"{label} requires a non-empty string for {key}")


def validate_reviewed_exceptions(version, reviewed):
    if not version.startswith("v1."):
        return
    if not isinstance(reviewed, (list, tuple)):
        raise ValueError(f"{version} reviewed exceptions must be a list")
    for index, entry in enumerate(reviewed):
        validate_exception(entry, f"{version} exception {index}")


def compare_baseline(version, current):
    published = FIXTURES / f"nuski-{version}.json.gz"
    released = json.loads(gzip.decompress(published.read_bytes()))
    reviewed = json.loads((FIXTURES / BASELINES[version]).read_bytes())
    validate_reviewed_exceptions(version, reviewed)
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
