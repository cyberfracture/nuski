#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Compile Nuski GLSL UI shaders to validated SPIR-V C++ uint32_t headers."""

import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "src" / "shaders"
TARGETS = (
    ("ui_sdf.vert", "ui_sdf_vert.spv.h", "kUiSdfVertSpv"),
    ("ui_sdf.frag", "ui_sdf_frag.spv.h", "kUiSdfFragSpv"),
)
COMPILER_PREFIX = "// glslc toolchain "
INCLUDES = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)


def shader_inputs(src: Path, seen: set):
    src = src.resolve()
    if src in seen:
        return
    seen.add(src)
    text = src.read_text(encoding="utf-8")
    yield text.encode("utf-8")
    for include in INCLUDES.findall(text):
        yield from shader_inputs(src.parent / include, seen)


def compile_spv(src: Path, work_dir: Path) -> bytes:
    spv = work_dir / f"{src.name}.spv"
    subprocess.run(["glslc", "--target-env=vulkan1.1", "-O", str(src), "-o", str(spv)], check=True)
    subprocess.run(["spirv-val", str(spv)], check=True)
    return spv.read_bytes()


def format_header(src: Path, raw: bytes, symbol: str, compiler: str) -> str:
    fingerprint = hashlib.sha256(b"\0".join([compiler.encode(), *shader_inputs(src, set()), raw]))
    words = struct.unpack(f"<{len(raw) // 4}I", raw)
    lines = [
        COMPILER_PREFIX + compiler,
        "// SHA-256 of toolchain, shader sources and SPIR-V " + fingerprint.hexdigest(),
        "#pragma once",
        "#include <cstdint>",
        "namespace nuski::gpu::shaders {",
        f"inline constexpr std::uint32_t {symbol}[] = {{",
    ]
    for i in range(0, len(words), 8):
        chunk = ", ".join(f"0x{w:08x}u" for w in words[i:i + 8])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("} // namespace nuski::gpu::shaders")
    return "\n".join(lines) + "\n"


def verify_other_compiler(src, actual, symbol, recorded, work_dir):
    # Different optimizer versions can emit different instructions. Validate
    # the checked-in module too, and verify every byte against its source stamp.
    words = re.findall(r"\b0x([0-9a-f]{8})u\b", actual)
    raw = b"".join(struct.pack("<I", int(word, 16)) for word in words)
    if not raw or format_header(src, raw, symbol, recorded) != actual:
        return False
    stored = work_dir / "shipped.spv"
    stored.write_bytes(raw)
    subprocess.run(["spirv-val", str(stored)], check=True)
    print(f"{src.name} verified source stamp and both modules (generated with {recorded})")
    return True


def process_shader(src, header, symbol, compiler, args, work_dir):
    expected = format_header(src, compile_spv(src, work_dir), symbol, compiler)
    if not args.check:
        header.write_text(expected, encoding="utf-8")
        return True
    actual = header.read_text(encoding="utf-8") if header.exists() else ""
    recorded = actual.partition("\n")[0].removeprefix(COMPILER_PREFIX)
    if args.portable and recorded and recorded != compiler:
        if verify_other_compiler(src, actual, symbol, recorded, work_dir):
            return True
    if actual != expected:
        print(f"Stale shader header: {header.relative_to(ROOT)}", file=sys.stderr)
        return False
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify generated SPIR-V headers without writing.")
    parser.add_argument("--portable", action="store_true",
                        help="With --check, validate stored modules and source stamps on other glslc versions.")
    args = parser.parse_args()
    if args.portable and not args.check:
        parser.error("--portable requires --check")
    compiler = " ".join(subprocess.check_output(["glslc", "--version"], text=True).split())
    with tempfile.TemporaryDirectory() as tmp:
        work_dir = Path(tmp)
        ok = all(
            process_shader(SHADERS / src, SHADERS / hdr, sym, compiler, args, work_dir)
            for src, hdr, sym in TARGETS
        )
    if not ok:
        print("Run: python3 scripts/compile_shaders.py", file=sys.stderr)
        return 1
    msg = "SPIR-V shader headers are up to date." if args.check else "Compiled and validated SPIR-V shader headers."
    print(msg)
    return 0


if __name__ == "__main__":
    sys.exit(main())
