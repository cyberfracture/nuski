#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Check source boundaries, Linux dependencies and the stripped Release size."""

import argparse
from graphlib import CycleError, TopologicalSorter
import json
import os
import platform
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIZE_LIMIT = 3 * 1024 * 1024 // 2
LINKED = {"libstdc++.so.6", "libm.so.6", "libgcc_s.so.1", "libc.so.6"}
LOADED = {
    "libwayland-client.so.0",
    "libxcb.so.1",
    "libxkbcommon.so.0",
    "libvulkan.so.1",
    "libpulse-simple.so.0",
    "libasound.so.2",
}
# Skip comments and quoted C++ literals while looking for direct calls and includes.
TOKENS = re.compile(
    r'//[^\n]*|/\*.*?\*/|R"(?P<delimiter>[^()\\\s]{0,16})\(.*?\)(?P=delimiter)"'
    r"""|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'"""
    r'|^[ \t]*#\s*include\s*["<](?P<header>[^">\n]+)[">]'
    r'|(?P<load>\bdlopen\s*\(\s*)(?:"(?P<library>[^"\\\n]+)"\s*,)?',
    re.MULTILINE | re.DOTALL,
)


def source_errors(text):
    for match in TOKENS.finditer(text):
        if match["header"] and match["header"].endswith((".c", ".cc", ".cpp", ".cxx", ".m", ".mm")):
            yield match.start(), "Include a header and compile the implementation separately"
        if match["load"] and match["library"] not in LOADED:
            name = match["library"] or "non-literal argument"
            yield match.start(), f"Unapproved dlopen library ({name})"


def cmake_text(path):
    return re.sub(r"#[^\n]*", "", path.read_text(encoding="utf-8"))


def suite_declarations(directory):
    # Only follow fragments listed in the suite map. A forgotten file beside
    # it, even one that contains add_test(), never reaches CTest.
    suites = cmake_text(directory / "suites.cmake")
    for group in re.findall(r"\bnuski_test_suite\s*\(\s*\S+\s+([^)]*)\)", suites):
        for name in group.split():
            yield cmake_text(directory / f"{name}.cmake")


def registered_sources(declarations):
    # Nuski's fragments pass scripts to add_test directly and name compiled
    # tests by executable target. Building a binary alone does not run it.
    commands = re.findall(r"\badd_test\s*\(([^)]*)\)", declarations)
    registered = set(re.findall(r"\btest_[\w-]+\.py\b", "\n".join(commands)))
    targets = set(re.findall(r'\bCOMMAND\s+"?([\w-]+)\b', "\n".join(commands)))
    # Python drivers such as the Unicode suites pipe fixtures to a built executable.
    targets.update(re.findall(r"\$<TARGET_FILE:([\w-]+)>", "\n".join(commands)))
    for target, sources in re.findall(r"\badd_executable\s*\(\s*([\w-]+)\s+([^)]*)\)", declarations):
        if target in targets:
            registered.update(re.findall(r"\btest_[\w-]+\.(?:cc|cpp|cxx|mm)\b", sources))
    return registered


def unregistered_tests(directory):
    registered = registered_sources("\n".join(suite_declarations(directory)))
    for file in sorted(directory.glob("test_*.*")):
        if file.suffix in {".cpp", ".cc", ".cxx", ".mm", ".py"} and file.name not in registered:
            yield f"tests/{file.name}: register this test with add_test in a fragment in tests/suites.cmake"


def module_includes(text):
    for token in TOKENS.finditer(text):
        header = token["header"]
        if header and header.startswith(("nuski/", "../")):
            yield header.split("/", 2)[1]


def check_module_cycles(graph):
    try:
        TopologicalSorter(graph).prepare()
    except CycleError as exc:
        # graphlib lists prerequisites first. Report the chain in include order.
        chain = " -> ".join(reversed(exc.args[1]))
        raise ValueError("Circular module includes: " + chain) from exc


def _parse_cmake_version(cmake_path):
    match = re.search(
        r"\bproject\s*\(\s*Nuski\b[^)]*\bVERSION\s+(\d+)\.(\d+)\.(\d+)(?=\s|\)|$)",
        cmake_text(cmake_path),
    )
    if not match:
        raise ValueError(f"Could not parse project(Nuski VERSION X.Y.Z) from {cmake_path}")
    return tuple(int(part) for part in match.groups())


def _define_value(text, name, value_pattern):
    pattern = rf"^[ \t]*#[ \t]*define[ \t]+{name}[ \t]+({value_pattern})[ \t]*(?://.*|/\*.*?\*/)?$"
    matches = re.findall(pattern, text, re.MULTILINE)
    return matches[0] if len(matches) == 1 else None


def _check_version_header(header_path, expected):
    if not header_path.is_file():
        return []
    text = header_path.read_text(encoding="utf-8")
    major, minor, patch = expected
    expected_str = f"{major}.{minor}.{patch}"
    checks = (
        ("NUSKI_VERSION_MAJOR", r"\d+", str(major)),
        ("NUSKI_VERSION_MINOR", r"\d+", str(minor)),
        ("NUSKI_VERSION_PATCH", r"\d+", str(patch)),
        ("NUSKI_VERSION_STRING", r'"[^"\n]*"', f'"{expected_str}"'),
    )
    errors = []
    for macro, pattern, want in checks:
        got = _define_value(text, macro, pattern)
        if got != want:
            errors.append(f"include/nuski/core/version.h: expected {macro} {want}, got {got!r}")
    return errors


def _check_mcp_version(mcp_path, expected_str):
    if not mcp_path.is_file():
        return []
    text = mcp_path.read_text(encoding="utf-8")
    errors = []
    const_match = re.search(r'^\s*SERVER_VERSION\s*=\s*(["\'])([^"\'\n]+)\1', text, re.MULTILINE)
    if const_match and const_match.group(2) != expected_str:
        errors.append(
            f"scripts/nuski_mcp.py: expected SERVER_VERSION {expected_str!r}, got {const_match.group(2)!r}"
        )
    info_match = re.search(
        r'["\']serverInfo["\']\s*:\s*\{[^}]*["\']version["\']\s*:\s*(["\'])([^"\'\n]+)\1',
        text,
    )
    if info_match and info_match.group(2) != expected_str:
        errors.append(
            f"scripts/nuski_mcp.py: expected serverInfo.version {expected_str!r}, got {info_match.group(2)!r}"
        )
    return errors


def check_version_parity(root=ROOT):
    expected = _parse_cmake_version(root / "CMakeLists.txt")
    expected_str = ".".join(str(part) for part in expected)
    errors = _check_version_header(root / "include/nuski/core/version.h", expected)
    errors.extend(_check_mcp_version(root / "scripts/nuski_mcp.py", expected_str))
    if errors:
        raise ValueError("\n".join(errors))
    return expected_str


def check_sources():
    errors = list(unregistered_tests(ROOT / "tests"))
    public = ROOT / "include/nuski"
    graph = {path.name: set() for path in public.iterdir() if path.is_dir()}
    for directory in (public, ROOT / "src", ROOT / "tests"):
        for path in sorted(directory.rglob("*")):
            if path.suffix not in {".h", ".hpp", ".cpp", ".cc", ".cxx", ".mm"}:
                continue
            text = path.read_text(encoding="utf-8")
            module = path.relative_to(directory).parts[0]
            if module in graph:
                graph[module].update(set(module_includes(text)).intersection(graph) - {module})
            for offset, reason in source_errors(text):
                line = text.count("\n", 0, offset) + 1
                errors.append(f"{path.relative_to(ROOT)}:{line}: {reason}")
    check_module_cycles(graph)
    check_version_parity(ROOT)
    if errors:
        raise ValueError("\n".join(errors))
    print("Test registration, module dependencies, version parity, source boundaries and explicit dlopen calls passed")


def check_needed(dynamic):
    needed = set(re.findall(r"\(NEEDED\).*?\[([^\]]+)\]", dynamic))
    if not needed:
        raise ValueError("No DT_NEEDED entries found. Verify readelf output and dynamic linking.")
    if needed - LINKED:
        raise ValueError("Unapproved DT_NEEDED entries: " + ", ".join(sorted(needed - LINKED)))
    return sorted(needed)


def check_size(size):
    if not 0 < size <= SIZE_LIMIT:
        raise ValueError(f"Stripped nuski_minimal is {size} bytes, budget is {SIZE_LIMIT}")
    print(f"Stripped nuski_minimal uses {size} of {SIZE_LIMIT} bytes")


def measure_binary(path):
    with tempfile.TemporaryDirectory() as tmp:
        stripped = Path(tmp) / "probe"
        subprocess.run(["strip", "-o", stripped, path], check=True)
        return {"bytes": path.stat().st_size, "strippedBytes": stripped.stat().st_size}


def check_consumer_symbols(symbols):
    # The fixed non-LTO label/button consumer needs UTF-8 validation only.
    # Static linking must not include the normalization tables with it.
    if "nuski::" not in symbols:
        raise ValueError("Expected unstripped symbols for the source consumer")
    if any(name in symbols for name in ("nuski::core::normalizeNfc", "nuski::core::normalizeNfkc",
                                        "::canonical_entries", "::compatible_entries")):
        raise ValueError("The source consumer pulled in Unicode normalization tables")


def check_binaries(files, report=None, compiler=None):
    sizes = {}
    for path in files:
        dynamic = subprocess.check_output(["readelf", "-d", path], text=True,
                                          env=dict(os.environ, LC_ALL="C"))
        print(f"{path.name} links {', '.join(check_needed(dynamic))}")
        if path.name == "source_consumer":
            check_consumer_symbols(subprocess.check_output(
                ["readelf", "--wide", "--symbols", "--demangle", path], text=True))
        sizes[path.name] = measure_binary(path)
        print(f"{path.name} stripped size {sizes[path.name]['strippedBytes']} bytes")
    # Only the fixed probe is budgeted. The managed sample, galleries and
    # non-LTO consumer exercise different module sets and build settings.
    if report:
        data = {"machine": platform.machine(), "compiler": compiler, "binaries": sizes}
        report.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
    check_size(sizes[files[0].name]["strippedBytes"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binaries", nargs="+", type=Path, help="Check ELF files, minimal app first")
    parser.add_argument("--size-report", type=Path, help="Record raw and stripped sizes as JSON")
    parser.add_argument("--compiler", help="Compiler ID and version for size comparisons")
    args = parser.parse_args()
    try:
        if args.binaries:
            check_binaries(args.binaries, args.size_report, args.compiler)
        else:
            check_sources()
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        print(exc, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
