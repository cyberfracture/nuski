#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Compare matched-host Nuski v0.7 large_workloads benchmark JSON reports."""

import argparse
import json
import math
from pathlib import Path
from statistics import median

METRICS = (
    "p50_us",
    "p95_us",
    "layoutPasses",
    "semanticPasses",
    "allocations",
    "bytesAllocated",
    "liveBytesDelta",
    "peakLiveBytesDelta",
)


def is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def is_operation(value):
    if not isinstance(value, dict):
        return False
    return all(metric in value and is_number(value[metric]) for metric in METRICS)


def extract_operations(report):
    workloads = report["benchmarks"]["large_workloads"]
    if not isinstance(workloads, dict):
        raise ValueError("large_workloads must be a JSON object")
    ops = {}
    for workload_name, workload in workloads.items():
        if not isinstance(workload, dict):
            raise ValueError(f"Workload {workload_name} must be a JSON object")
        for key, value in workload.items():
            if is_operation(value):
                ops[f"{workload_name}.{key}"] = {metric: float(value[metric]) for metric in METRICS}
    if not ops:
        raise ValueError("No large_workloads operations found")
    return ops


def load_group(paths, label):
    if not paths:
        raise ValueError(f"Missing {label} reports")
    return [extract_operations(json.loads(path.read_bytes())) for path in paths]


def verify_matching_ops(before_ops, after_ops):
    expected = set(before_ops[0].keys())
    for group in (before_ops, after_ops):
        for entry in group:
            if set(entry.keys()) != expected:
                raise ValueError("Mismatched large_workloads operations across reports")
    return sorted(expected)


def metric_ratio(before_value, after_value):
    if before_value == 0.0:
        return None
    return after_value / before_value


def compare_metric(before_ops, after_ops, op, metric):
    before_med = median(entry[op][metric] for entry in before_ops)
    after_med = median(entry[op][metric] for entry in after_ops)
    return {
        "before": before_med,
        "after": after_med,
        "delta": after_med - before_med,
        "ratio": metric_ratio(before_med, after_med),
    }


def compare_reports(before_paths, after_paths):
    before_ops = load_group(before_paths, "before")
    after_ops = load_group(after_paths, "after")
    names = verify_matching_ops(before_ops, after_ops)
    operations = {
        op: {metric: compare_metric(before_ops, after_ops, op, metric) for metric in METRICS}
        for op in names
    }
    return {
        "beforeCount": len(before_ops),
        "afterCount": len(after_ops),
        "metrics": list(METRICS),
        "operations": operations,
    }


def format_value(value):
    if abs(value) >= 100.0 and value == math.trunc(value):
        return f"{int(value)}"
    return f"{value:.2f}"


def format_ratio(value):
    return "n/a" if value is None else f"{value:.3f}x"


def print_table(result):
    header = f"{'Operation':<46} {'Metric':<18} {'Before':>12} {'After':>12} {'Delta':>12} {'Ratio':>8}"
    print(header)
    print("-" * len(header))
    for op, metrics in result["operations"].items():
        for metric in METRICS:
            item = metrics[metric]
            print(
                f"{op:<46} {metric:<18} "
                f"{format_value(item['before']):>12} {format_value(item['after']):>12} "
                f"{format_value(item['delta']):>12} {format_ratio(item['ratio']):>8}"
            )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, nargs="+", required=True)
    parser.add_argument("--after", type=Path, nargs="+", required=True)
    parser.add_argument("--json", type=Path, help="Optional path for JSON comparison output")
    args = parser.parse_args()
    try:
        result = compare_reports(args.before, args.after)
        if args.json:
            args.json.parent.mkdir(parents=True, exist_ok=True)
            args.json.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print_table(result)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
