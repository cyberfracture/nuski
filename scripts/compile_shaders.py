#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Compile Nuski GLSL UI shaders to validated SPIR-V C++ uint32_t headers."""

import argparse
from pathlib import Path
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


def compile_spv(src: Path, work_dir: Path) -> bytes:
    spv = work_dir / f"{src.name}.spv"
    subprocess.run(["glslc", "--target-env=vulkan1.1", "-O", str(src), "-o", str(spv)], check=True)
    subprocess.run(["spirv-val", str(spv)], check=True)
    return spv.read_bytes()


def format_header(raw: bytes, symbol: str) -> str:
    words = struct.unpack(f"<{len(raw) // 4}I", raw)
    lines = [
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


def process_shader(src: Path, header: Path, symbol: str, check: bool, work_dir: Path) -> bool:
    expected = format_header(compile_spv(src, work_dir), symbol)
    if not check:
        header.write_text(expected, encoding="utf-8")
        return True
    actual = header.read_text(encoding="utf-8") if header.exists() else ""
    if actual != expected:
        print(f"Stale shader header: {header.relative_to(ROOT)}", file=sys.stderr)
        return False
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify generated SPIR-V headers without writing.")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work_dir = Path(tmp)
        ok = all(
            process_shader(SHADERS / src, SHADERS / hdr, sym, args.check, work_dir)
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
