#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Verify docs/nuski_api_spec.json matches current public headers."""

import difflib
import json
from pathlib import Path
import sys

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent
SPEC_PATH = ROOT / "docs" / "nuski_api_spec.json"

sys.path.insert(0, str(SCRIPT_DIR))
import gen_api_spec  # noqa: E402


def expected_payload() -> str:
    return json.dumps(gen_api_spec.generate(), separators=(",", ":"), sort_keys=True) + "\n"


def pretty_lines(raw: str) -> list[str]:
    try:
        parsed = json.loads(raw)
        return json.dumps(parsed, indent=2, sort_keys=True).splitlines(keepends=True)
    except json.JSONDecodeError:
        return raw.splitlines(keepends=True)


def print_diff(actual: str, expected: str) -> None:
    diff = list(difflib.unified_diff(
        pretty_lines(actual),
        pretty_lines(expected),
        fromfile="docs/nuski_api_spec.json",
        tofile="generated",
        n=2,
    ))
    limit = 80
    for line in diff[:limit]:
        sys.stderr.write(line)
    if len(diff) > limit:
        sys.stderr.write(f"... ({len(diff) - limit} more diff lines)\n")


def main() -> int:
    expected = expected_payload()
    if not SPEC_PATH.exists():
        print("Missing docs/nuski_api_spec.json. Run: python3 scripts/gen_api_spec.py -o docs/nuski_api_spec.json",
              file=sys.stderr)
        return 1
    actual = SPEC_PATH.read_text(encoding="utf-8")
    if actual == expected:
        print("API spec is up to date.")
        return 0
    print("API spec drift detected in docs/nuski_api_spec.json:", file=sys.stderr)
    print_diff(actual, expected)
    print("Run: python3 scripts/gen_api_spec.py -o docs/nuski_api_spec.json", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
