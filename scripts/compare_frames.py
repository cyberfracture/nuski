#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Check 1,000-widget frame budgets and compare full runs from the same builder."""

import argparse
import json
import math
from pathlib import Path
from statistics import median

WARM = "widget_tree_1k_build"
MUTATED = "widget_tree_1k_mutation"
PRIM_SIZE = 64


def count(sample, key):
    result = sample[key]
    if type(result) is not int or result < 0:
        raise ValueError(f"Invalid {key} count {result!r}")
    return result


def check_warm(sample, n):
    if count(sample, "retainedHits") != n:
        raise ValueError("Every warm frame must hit the full cache")
    for key in ("allocations", "layoutPasses", "warmShapeMisses", "warmEllipsizeMisses", "warmRasterizations"):
        if count(sample, key):
            raise ValueError(f"Unexpected warm {key}")
    if count(sample, "primBytesCopied") != n * count(sample, "prims") * PRIM_SIZE:
        raise ValueError("Expected one primitive buffer copy per warm frame")


def check_mutation(sample, n, historical=False):
    if count(sample, "iterations") != n or count(sample, "retainedHits"):
        raise ValueError("Mutation workload skipped")
    if count(sample, "subtreeHits") < 332 * n:
        raise ValueError("Lost reuse of unchanged rows")
    budget = 1000 if historical else 76
    if count(sample, "layoutPasses") > n or count(sample, "allocations") > budget * n:
        raise ValueError("Mutation layout or allocation budget exceeded")
    # The caption grows during the run. Allow one replay and one capture at its final length.
    if not 0 < count(sample, "primBytesCopied") <= 2 * n * count(sample, "prims") * PRIM_SIZE:
        raise ValueError("Mutation primitive copy budget exceeded")


def frame_sample(report, historical=False):
    data = report["benchmarks"]
    warm = data[WARM]
    n = count(warm, "iterations")
    if report["mode"] != "benchmark" or n < 25:
        raise ValueError("Expected a full run with at least 25 samples")
    if historical and MUTATED not in data:
        # Older reports emitted the final (mutated) primitive count on the warm record.
        changed, prims = warm["mutated_p50_us"], count(warm, "prims")
    else:
        mutation = data[MUTATED]
        check_warm(warm, n)
        check_mutation(mutation, n, historical)
        changed, prims = mutation["p50_us"], count(mutation, "prims")
    timings = (warm["p50_us"], changed)
    if not prims or not all(math.isfinite(value) and value > 0 for value in timings):
        raise ValueError("Invalid frame sample")
    return (n, prims), timings


def matching_samples(before, after):
    old = [frame_sample(report, historical=True) for report in before]
    new = [frame_sample(report) for report in after]
    if not old or not new or len({shape for shape, _ in old + new}) != 1:
        raise ValueError("Missing or mismatched frame workloads")
    return old, new


def compare(before, after, min_gain=20):
    if not 0 <= min_gain < 100:
        raise ValueError("Expected a mutation gain percentage in [0, 100)")
    old, new = matching_samples(before, after)
    failures = []
    for index, (name, limit) in enumerate((("Unchanged", 1.05), ("One label", 1 - min_gain / 100))):
        baseline = median(times[index] for _, times in old)
        candidate = median(times[index] for _, times in new)
        print(f"{name} {baseline:.3f} -> {candidate:.3f} us ({candidate / baseline - 1:+.1%})")
        if candidate / baseline > limit:
            failures.append(name)
    if failures:
        raise ValueError("Frame time budget exceeded for " + ", ".join(failures))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, nargs="+", required=True)
    parser.add_argument("--after", type=Path, nargs="+", required=True)
    parser.add_argument("--min-gain", type=float, default=20, help="Required mutation savings in percent")
    args = parser.parse_args()
    try:
        compare([json.loads(path.read_bytes()) for path in args.before],
                [json.loads(path.read_bytes()) for path in args.after], args.min_gain)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
