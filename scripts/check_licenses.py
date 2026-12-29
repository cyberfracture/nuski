#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Verify Nuski license files, exact SPDX headers, fixture identity, and hygiene."""

import hashlib
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
DUAL = "GPL-3.0-only OR LicenseRef-Nuski-Commercial"
DUAL_UNICODE = "(GPL-3.0-only OR LicenseRef-Nuski-Commercial) AND Unicode-3.0"
MIT_SCRIPTS = frozenset({"nuski_api.py", "nuski_mcp.py", "nuski_scaffold.py", "verify_sdk.py"})
UNICODE_FILES = frozenset({"src/core/unicode_norm.cpp", "src/gfx/unicode_props.cpp", "include/nuski/i18n/i18n.h"})
GENERATED_SUFFIXES = (".spv.h", ".dxbc.h", ".dxil.h", ".metallib.h")
CODE_SUFFIXES = frozenset({".h", ".hpp", ".cpp", ".mm", ".vert", ".frag", ".metal", ".hlsl"})
SPDX_RE = re.compile(r"SPDX-License-Identifier:\s*([^\r\n]+)")
TEST_FONT_SHA256 = "76873290c85776efc7250836d3b5609ea198dcbd55e315691b785eec687c58fa"

REQUIRED_FILES = (
    "LICENSE",
    "LICENSING.md",
    "COMMERCIAL-LICENSE.md",
    "legal/COMMERCIAL-EULA.md",
    "THIRD_PARTY_NOTICES.md",
    "CONTRIBUTING.md",
    "CLA.md",
    "CORPORATE-CLA.md",
    "GOVERNANCE.md",
    "SECURITY.md",
    "SUPPORT.md",
    "llms.txt",
    "AGENTS.md",
    "docs/agent-quickstart.md",
    "tests/fixtures/OFL-1.1.txt",
    "tests/fixtures/test_sans.ttf",
    "tests/fixtures/test_sans.ttf.license",
    "examples/minimal_starter/LICENSE",
    "LICENSES/GPL-3.0-only.txt",
    "LICENSES/MIT-0.txt",
    "LICENSES/MIT.txt",
    "LICENSES/OFL-1.1.txt",
    "LICENSES/Unicode-3.0.txt",
    "LICENSES/LicenseRef-Nuski-Commercial.txt",
    "release/allowed_signers",
)

CMAKE_FILES = (
    "CMakeLists.txt",
    "cmake/NuskiCompilerCheck.cmake.in",
    "cmake/NuskiConfig.cmake.in",
    "cmake/embed_metal_source.cmake",
    "examples/settings/CMakeLists.txt",
)

STARTER_FILES = (
    "examples/minimal_starter/CMakeLists.txt",
    "examples/minimal_starter/main.cpp",
    "examples/minimal_starter/widget_template.h",
    "examples/minimal_starter/widget_template.cpp",
)

LEAK_CHECK_FILES = (
    "CMakeLists.txt",
    "README.md",
    "AGENTS.md",
    "llms.txt",
    "LICENSING.md",
    "COMMERCIAL-LICENSE.md",
    "legal/COMMERCIAL-EULA.md",
    "THIRD_PARTY_NOTICES.md",
    "CONTRIBUTING.md",
    "CLA.md",
    "CORPORATE-CLA.md",
    "GOVERNANCE.md",
    "SUPPORT.md",
    "SECURITY.md",
    "docs/agent-quickstart.md",
    "docs/compatibility.md",
    "docs/roadmap.md",
    "docs/testing.md",
    "CHANGELOG.md",
    "tests/fixtures/README.md",
)

FORBIDDEN_SUBSTRINGS = (
    "link" + "ula",
    "/" + "home" + "/",
    "/" + "Users" + "/",
)


def is_generated_shader(path: Path) -> bool:
    return path.name.endswith(GENERATED_SUFFIXES)


def extract_spdx(path: Path) -> str | None:
    header = path.read_text(encoding="utf-8", errors="replace")[:512]
    match = SPDX_RE.search(header)
    return match.group(1).strip() if match else None


def check_required_files(root: Path) -> list[str]:
    errors = [f"Missing required file: {rel}" for rel in REQUIRED_FILES if not (root / rel).is_file()]
    font = root / "tests/fixtures/test_sans.ttf"
    if font.is_file():
        digest = hashlib.sha256(font.read_bytes()).hexdigest()
        if digest != TEST_FONT_SHA256:
            errors.append(f"Unexpected SHA-256 for tests/fixtures/test_sans.ttf: {digest}")
    return errors


def collect_code_files(root: Path) -> list[Path]:
    files: list[Path] = []
    for folder in ("include", "src", "tests", "examples/settings"):
        base = root / folder
        if not base.exists():
            continue
        for path in base.rglob("*"):
            if path.is_file() and path.suffix in CODE_SUFFIXES and not is_generated_shader(path):
                files.append(path)
    return sorted(files)


def check_dual_sources(root: Path) -> list[str]:
    errors: list[str] = []
    targets = collect_code_files(root) + [root / rel for rel in CMAKE_FILES]
    for path in targets:
        if not path.is_file():
            errors.append(f"Missing build file: {path.relative_to(root)}")
            continue
        rel = path.relative_to(root).as_posix()
        expected = DUAL_UNICODE if rel in UNICODE_FILES else DUAL
        actual = extract_spdx(path)
        if actual != expected:
            errors.append(f"Expected SPDX '{expected}', got '{actual}': {rel}")
    return errors


def check_starter_and_scripts(root: Path) -> list[str]:
    errors: list[str] = []
    for rel in STARTER_FILES:
        path = root / rel
        if not path.is_file() or extract_spdx(path) != "MIT-0":
            errors.append(f"Expected exact MIT-0 SPDX header: {rel}")
    for path in sorted((root / "scripts").glob("*.py")) + sorted((root / "tests").glob("*.py")):
        expected = "MIT" if path.parent.name == "scripts" and path.name in MIT_SCRIPTS else DUAL
        if extract_spdx(path) != expected:
            errors.append(f"Expected exact SPDX '{expected}': {path.relative_to(root)}")
    return errors


def check_leaks(root: Path) -> list[str]:
    errors: list[str] = []
    for rel in LEAK_CHECK_FILES:
        path = root / rel
        if not path.is_file():
            continue
        lower = path.read_text(encoding="utf-8", errors="replace").lower()
        for token in FORBIDDEN_SUBSTRINGS:
            if token.lower() in lower:
                errors.append(f"Forbidden path or sibling-repo token in {rel}")
    return errors


def main() -> int:
    errors = (
        check_required_files(ROOT)
        + check_dual_sources(ROOT)
        + check_starter_and_scripts(ROOT)
        + check_leaks(ROOT)
    )
    for err in errors:
        print(err, file=sys.stderr)
    if errors:
        print(f"License check failed with {len(errors)} issue(s).", file=sys.stderr)
        return 1
    print("License and SPDX check passed (0 issues).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
