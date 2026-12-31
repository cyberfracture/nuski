#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Compare Nuski and Dear ImGui on the same Metal display with asynchronous receipts."""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import math
from pathlib import Path
import statistics
import subprocess
import sys
import time

import benchmark

ROOT = benchmark.ROOT
SCENES = ("tiles", "bars", "dense")
CASES = ("reference", "imgui", "render", "two", "combined")
PEERS = ("imgui", "two")
WARM, MEASURED = 24, 120
TOTAL = WARM + MEASURED
COLUMNS = ("startS", "drawableWaitS", "beforeCommitS", "gpuS", "presentedS", "solids", "batches")


def build(directory, jobs):
    targets = (("peers", ROOT / "benchmarks/peers", "desktop-imgui-metal", "-DDESKTOP=ON", "-DWITH_IMGUI=ON"),
               ("nuski", ROOT, "desktop-nuski-metal", "-DNUSKI_BUILD_TESTS=ON", "-DNUSKI_SANITIZERS=OFF"))
    paths = []
    for folder, src, target, *options in targets:
        dest = directory / folder
        subprocess.run(["cmake", "-G", "Ninja", "-S", src, "-B", dest, "-DCMAKE_BUILD_TYPE=Release",
                        "-DNUSKI_METAL_PROBE=ON", *options], check=True)
        subprocess.run(["cmake", "--build", dest, "--parallel", str(jobs), "--target", target], check=True)
        paths.append(dest / target)
    return {case: paths[0 if case in PEERS else 1] for case in CASES}


def decode_frame(line, index):
    tag, number, *fields = line.split()
    if tag != "FRAME" or int(number) != index or len(fields) != len(COLUMNS):
        raise ValueError(f"Malformed or reordered frame {index}")
    values = list(map(float, fields[:5]))
    if not all(map(math.isfinite, values)):
        raise ValueError("Nonfinite sample")
    start, wait, submit, gpu, shown = values
    if not 0 < start <= start + wait <= submit or gpu <= 0:
        raise ValueError(f"Unavailable command timing at frame {index}")
    if shown < 0 and shown != -1 or 0 < shown < submit:
        raise ValueError(f"Invalid presentation time at frame {index}")
    return values + list(map(int, fields[5:]))


def metadata(output, case):
    lines = output.splitlines()
    header = next(s for s in lines if s.startswith("METAL\t"))
    _, version, device, w, h, depth = header.split("\t")
    data = json.loads(next(s for s in lines if s.startswith("{")))
    if data["backend"] != "Metal" or data["size"] != [int(w), int(h)] or data["version"] != version:
        raise ValueError("Inconsistent device or surface metadata")
    if int(depth) != (2 if case in ("two", "combined") else 3):
        raise ValueError("Unexpected drawable count")
    return data, device, version, int(depth)


def check_path(case, samples):
    solid = any(r[5] for r in samples)
    if case in ("combined", "render") and not solid:
        raise ValueError("Solid Metal pipeline inactive")
    if case == "reference" and solid:
        raise ValueError("Reference unexpectedly used the solid shader")


def startup(output):
    line = next(s for s in output.splitlines() if s.startswith("STARTUP "))
    submitted, visible, dropped = map(int, line.split()[1:])
    if visible < 1 or dropped < 0 or submitted < visible + dropped:
        raise ValueError("Missing first presentation")
    return dict(submitted=submitted, presented=visible, dropped=dropped, pending=submitted - visible - dropped)


def decode(output, case):
    data, device, version, depth = metadata(output, case)
    rows = [s for s in output.splitlines() if s.startswith("FRAME ")]
    if len(rows) != TOTAL * len(SCENES) or data["frames"] != len(rows):
        raise ValueError("Incomplete run")
    samples = [decode_frame(line, i) for i, line in enumerate(rows)]
    check_path(case, samples)
    return dict(case=case, size=data["size"], device=device, version=version, drawables=int(depth),
                startup=startup(output), frames=samples)


def distribution(values):
    if not values:
        return None
    ordered = sorted(values)
    return dict(n=len(ordered), p50=statistics.median(ordered), p99=ordered[math.ceil(.99 * len(ordered)) - 1])


def intervals(samples):
    gaps = []
    for before, after in zip(samples, samples[1:]):
        if min(before[4], after[4]) <= 0:
            continue
        if after[4] <= before[4]:
            raise ValueError("Non-increasing presentation time")
        gaps.append((after[4] - before[4]) * 1e3)
    return gaps


def summarize(launches, scene):
    start = SCENES.index(scene) * TOTAL + WARM
    frames, gaps = [], []
    for launch in launches:
        sequence = launch["frames"][start - 1:start + MEASURED]
        frames.extend(sequence[1:])
        gaps.extend(intervals(sequence))
    return stats(frames, gaps)


def stats(frames, gaps):
    shown = [f for f in frames if f[4] > 0]
    return dict(measured=len(frames), presented=len(shown), dropped=sum(f[4] == 0 for f in frames),
                pending=sum(f[4] < 0 for f in frames), intervalMs=distribution(gaps),
                hz=1000 / statistics.mean(gaps) if len(gaps) == len(frames) else None,
                ageMs=distribution([(f[4] - f[0]) * 1e3 for f in shown]),
                gpuUs=distribution([f[3] * 1e6 for f in frames]),
                hostUs=distribution([(f[2] - f[0] - f[1]) * 1e6 for f in frames]),
                waitMs=distribution([f[1] * 1e3 for f in frames]))


def aggregate(launches, rounds):
    if len({(row["device"], *row["size"]) for row in launches}) != 1:
        raise ValueError("Device or resolution changed across applications")
    result = {}
    for case in CASES:
        group = [row for row in launches if row["case"] == case]
        if len(group) != rounds:
            raise ValueError("Unbalanced runs")
        result[case] = {name: summarize(group, name) for name in SCENES}
    return result


def collect(paths, rounds):
    launches = []
    for i in range(rounds):
        # Rotate first launch. Each case occupies every position once in five rounds.
        for case in CASES[i % len(CASES):] + CASES[:i % len(CASES)]:
            print(f"Round {i+1}/{rounds}  {case}", flush=True)
            data = subprocess.check_output([paths[case], case], timeout=45, text=True)
            launches.append(decode(data, case))
    return launches


def run(args):
    digest = benchmark.source_digest()
    paths = build(args.build_dir, args.jobs)
    host = benchmark.system_info(args.build_dir / "nuski", ("nuski", "imgui"))
    hashes = {k: hashlib.sha256(p.read_bytes()).hexdigest() for k, p in paths.items()}
    if args.build_only:
        return
    time.sleep(5)
    start = datetime.datetime.now(datetime.timezone.utc).isoformat()
    launches = collect(paths, args.rounds)
    if digest != benchmark.source_digest():
        raise ValueError("Source changed during measurement")
    summaries = aggregate(launches, args.rounds)
    report = dict(schema="nuski.metal.v1", utc=start, sourceSha256=digest, binarySha256=hashes,
                  host=host, rounds=args.rounds, warmup=WARM, measured=MEASURED, columns=COLUMNS,
                  scenes=SCENES, summary=summaries, launches=launches)
    benchmark.write_report(args.output, report)
    print("Scene  case  presented  GPU (us)  frame age (ms)  drawable wait (ms)")
    for name in SCENES:
        for case, result in summaries.items():
            row = result[name]
            age = row["ageMs"]
            print(name, case, row["presented"], round(row["gpuUs"]["p50"], 2),
                  round(age["p50"], 2) if age else "unavailable", round(row["waitMs"]["p50"], 2))
    print(args.output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/metal-compare")
    parser.add_argument("--output", type=Path, default=ROOT / "build/metal-compare/metal.json")
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--build-only", action="store_true")
    args = parser.parse_args()
    if sys.platform != "darwin" or args.rounds < 1 or args.jobs < 1:
        parser.error("Requires macOS, positive rounds and positive jobs")
    try:
        run(args)
    except (OSError, subprocess.SubprocessError, ValueError, StopIteration, KeyError) as exc:
        parser.exit(1, f"Metal comparison failed. {exc}\n")


if __name__ == "__main__":
    main()
