# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Guard text wrapping, incremental editor layout and damage rendering."""

import json
import math
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import compare_frames


def require_savings(operation, cached, full):
    if not (math.isfinite(cached) and math.isfinite(full) and 0 < cached <= full / 2):
        raise ValueError(f"{operation} median {cached} us exceeded half of the full {full} us")
    print(f"{operation} median {cached:.1f} us ({cached / full:.1%} of full)")


def check_wrap(data, name, count):
    short, full = data[name + "Short"], data[name + "Full"]
    if short["repeats"] * 4 != count or full["repeats"] != count:
        raise ValueError(f"{name} wrap workload changed")
    if min(short["iterations"], full["iterations"]) < 25:
        raise ValueError(f"Insufficient {name} wrap samples")
    a, b = short["p50_us"], full["p50_us"]
    # Four times the input should take about 4x the time. Quadratic work takes 16x.
    if not (math.isfinite(a) and 0 < a and 0 < b <= a * 8 and b < 2_000_000):
        raise ValueError(f"{name} wrap medians exceeded budget ({a} us to {b} us)")
    print(f"{name} wrap median grew {b / a:.2f}x with 4x the input")


def check_report(report):
    if report["mode"] != "benchmark":
        raise ValueError("Expected a full Release benchmark run")
    compare_frames.frame_sample(report)
    data = report["benchmarks"]
    check_wrap(data["narrow_wrap"], "soft", 20000)
    check_wrap(data["narrow_wrap"], "mixed", 5000)
    editor = data["wrapped_editor_100_lines"]
    damage = data["sw_1080p_full_vs_5pct_damage"]
    samples = [editor, editor["append"], editor["moveCaret"], editor["resize"], damage]
    if any(sample["iterations"] < 25 for sample in samples):
        raise ValueError("Expected at least 25 samples per operation")
    if editor["bytes"] < 8600 or not 0 < damage["damagedAreaRatio"] < 0.1:
        raise ValueError("Editor or damage workload changed")
    reflow = editor["resize"]["p50_us"]
    require_savings("Editor repaint", editor["p50_us"], reflow)
    for operation in ("moveCaret", "append"):
        require_savings(operation, editor[operation]["p50_us"], reflow)
    require_savings("Damage repaint", damage["inc_p50_us"], damage["full_p50_us"])


def main(binary, output):
    result = subprocess.run([binary], stdout=subprocess.PIPE, check=True, timeout=240)
    Path(output).write_bytes(result.stdout)
    check_report(json.loads(result.stdout))


if __name__ == "__main__":
    main(*sys.argv[1:])
