#!/usr/bin/env python3
"""Compile Nuski GLSL UI shaders to validated SPIR-V C++ uint32_t headers."""

from pathlib import Path
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "src" / "shaders"


def compile_one(src: Path, header: Path, symbol: str) -> None:
    spv = src.with_suffix(src.suffix + ".spv")
    subprocess.run(["glslc", "--target-env=vulkan1.1", "-O", str(src), "-o", str(spv)], check=True)
    subprocess.run(["spirv-val", str(spv)], check=True)
    raw = spv.read_bytes()
    spv.unlink()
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
    header.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    compile_one(SHADERS / "ui_sdf.vert", SHADERS / "ui_sdf_vert.spv.h", "kUiSdfVertSpv")
    compile_one(SHADERS / "ui_sdf.frag", SHADERS / "ui_sdf_frag.spv.h", "kUiSdfFragSpv")
    print("Compiled and validated SPIR-V shader headers.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
