#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Enforce a cyclomatic complexity limit of 10 on all Nuski C++, ObjC++, and Python code."""

import argparse
from importlib.metadata import version
import json
from pathlib import Path
import sys

LIMIT = 10
LIZARD_VERSION = "1.24.1"
ROOT = Path(__file__).resolve().parents[1]
SCAN_DIRS = ("include", "src", "tests", "scripts", "examples/settings")
SCAN_SUFFIXES = (".cpp", ".h", ".hpp", ".mm", ".py")


def is_generated_shader(path: Path) -> bool:
    name = path.name
    return name.endswith((".spv.h", ".dxil.h", ".dxbc.h", ".metallib.h"))


def source_files(root: Path):
    result = []
    for folder in SCAN_DIRS:
        base = root / folder
        if not base.exists():
            continue
        for path in base.rglob("*"):
            if path.suffix in SCAN_SUFFIXES and not is_generated_shader(path):
                result.append(path)
    return sorted(result)


def analyze(lizard, root: Path):
    functions = []
    files = source_files(root)
    for path in files:
        for fn in lizard.analyze_file(str(path)).function_list:
            functions.append({
                "file": str(path.relative_to(root)),
                "line": fn.start_line,
                "name": fn.name,
                "complexity": fn.cyclomatic_complexity,
            })
    return {
        "lizard_version": LIZARD_VERSION,
        "limit": LIMIT,
        "files": len(files),
        "functions": functions,
    }


def lint(report: dict) -> int:
    functions = report["functions"]
    violations = [fn for fn in functions if fn["complexity"] > LIMIT]
    for fn in violations:
        print(
            f"{fn['file']}:{fn['line']}: {fn['name']}: "
            f"cyclomatic complexity {fn['complexity']} exceeds {LIMIT}",
            file=sys.stderr,
        )
    maximum = max((fn["complexity"] for fn in functions), default=0)
    print(
        f"Complexity lint: {report['files']} files, {len(functions)} functions, "
        f"maximum {maximum}, limit {LIMIT}, {len(violations)} violations."
    )
    return int(bool(violations))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", type=Path, help="Save machine-readable complexity report.")
    args = parser.parse_args()
    try:
        import lizard
    except ImportError:
        print("Install lint dependencies with: python -m pip install -r requirements-lint.txt", file=sys.stderr)
        return 2
    if version("lizard") != LIZARD_VERSION:
        print(f"Use lizard=={LIZARD_VERSION} from requirements-lint.txt.", file=sys.stderr)
        return 2
    report = analyze(lizard, ROOT)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return lint(report)


if __name__ == "__main__":
    sys.exit(main())
