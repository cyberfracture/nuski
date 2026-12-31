#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Trace Nuski's three D3D12 rendering paths in an isolated Windows build."""

import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

import benchmark
from benchmark_desktop import COUNT, GPU_PREFERENCES, KEYS, WARM, direct3d_device, validate

MODES = ("general", "blend", "default")
TOTAL = WARM + COUNT
COLUMNS = ("gpuUs", "dxgiWaitUs", "presentUs", "intervalUs")


def build(directory, jobs):
    subprocess.run(["cmake", "-G", "Ninja", "-S", benchmark.ROOT, "-B", directory,
                    "-DCMAKE_BUILD_TYPE=Release", "-DNUSKI_BUILD_TESTS=ON", "-DNUSKI_D3D12_PROBE=ON",
                    "-DNUSKI_SANITIZERS=OFF", "-DCMAKE_COMPILE_WARNING_AS_ERROR=ON"], check=True)
    subprocess.run(["cmake", "--build", directory, "--parallel", str(jobs),
                    "--target", "desktop-nuski"], check=True)


def sample(line, index, mode):
    tag, position, path, gpu, wait, present = line.split()
    if tag != "FRAME" or int(position) != index:
        raise ValueError(f"Missing or reordered frame {index}")
    if int(path) not in {"general": (0,), "blend": (1,), "default": (1, 2, 3)}[mode]:
        raise ValueError(f"Unexpected shader path at frame {index}")
    values = list(map(float, (gpu, wait, present)))
    if values[0] <= 0 or not all(0 <= v < 75e6 for v in values):
        raise ValueError(f"Invalid GPU timestamp or missing DXGI permit at frame {index}")
    return values


def metadata(lines):
    data, = [json.loads(s) for s in lines if s.startswith("{")]
    validate(data)
    header, = [s for s in lines if s.startswith("D3D12\t")]
    _, device, count = header.split("\t")
    if data["backend"] != "D3D12" or direct3d_device(data)["device"] != device:
        raise ValueError("Missing D3D12 device")
    return data, device, int(count)


def decode(output, mode):
    lines = output.splitlines()
    data, device, count = metadata(lines)
    frames = [s for s in lines if s.startswith("FRAME ")]
    if len(frames) != count or len(frames) != data["frames"]:
        raise ValueError("Incomplete D3D12 trace")
    timings = [sample(s, i, mode) for i, s in enumerate(frames)]
    scenes = {}
    for i, key in enumerate(KEYS):
        start = i * TOTAL + WARM
        scenes[key] = [row + [us] for row, us in zip(timings[start:start + COUNT], data["scenes"][key], strict=True)]
    return (device, data["adapterId"], data["size"], data["version"]), scenes


def collect(binary, rounds):
    rows = {mode: {k: [] for k in KEYS} for mode in MODES}
    identity = None
    for r in range(rounds):
        shift = r % len(MODES)
        for mode in MODES[shift:] + MODES[:shift]:
            print(f"Round {r + 1}/{rounds}  {mode}", flush=True)
            output = subprocess.check_output([binary], env=dict(os.environ, NUSKI_D3D12_PATH=mode),
                                             timeout=45, encoding="utf-8")
            current, scenes = decode(output, mode)
            if identity and identity != current:
                raise ValueError("D3D12 device, size or version changed between launches")
            identity = current
            for key, samples in scenes.items():
                rows[mode][key].extend(samples)
    return identity, rows


def sha256(binary):
    return hashlib.sha256(binary.read_bytes()).hexdigest()


def run(args):
    directory = args.build_dir.resolve()
    digest = benchmark.source_digest()
    binary = directory / "desktop-nuski.exe"
    stamp = directory / "d3d12-build.json"
    if not args.run_only:
        build(directory, args.jobs)
        if digest != benchmark.source_digest():
            raise ValueError("Source changed during build")
        benchmark.write_report(stamp, dict(sourceSha256=digest, binarySha256=sha256(binary)))
    fingerprint = sha256(binary)
    if json.loads(stamp.read_bytes()) != dict(sourceSha256=digest, binarySha256=fingerprint):
        raise ValueError("Stale D3D12 probe. Rebuild with scripts/benchmark_d3d12.py --build-only")
    host = benchmark.system_info(directory, ["nuski"])
    if args.build_only:
        return
    time.sleep(5)
    start = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds")
    (device, adapter, size, version), frames = collect(binary, args.rounds)
    if version != host["nuskiVersion"] or fingerprint != sha256(binary):
        raise ValueError("D3D12 probe binary changed")
    if digest != benchmark.source_digest():
        raise ValueError("Source changed during measurement")
    report = dict(schema="nuski.d3d12.v1", host=host, utc=start, logicalSize=[960, 600], size=size,
                  device=device, adapterId=adapter, gpuPreference=os.environ.get("NUSKI_D3D12_GPU", "default"),
                  baseSourceSha256=digest, binarySha256=fingerprint, instrumented=True,
                  rounds=args.rounds, warmupFrames=WARM, framesPerScene=COUNT, columns=COLUMNS,
                  frames=frames)
    benchmark.write_report(args.output or directory / "d3d12.json", report)
    print("Saved", args.output or directory / "d3d12.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=benchmark.ROOT / "build/d3d12-compare")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--gpu", choices=GPU_PREFERENCES, help="Windows Direct3D adapter preference")
    parser.add_argument("--jobs", type=int, default=4)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--build-only", action="store_true")
    group.add_argument("--run-only", action="store_true")
    args = parser.parse_args()
    if sys.platform != "win32" or not 1 <= args.rounds <= 20 or args.jobs < 1:
        parser.error("Requires Windows, 1 to 20 rounds and positive jobs")
    if args.gpu:
        os.environ["NUSKI_D3D12_GPU"] = args.gpu
    try:
        run(args)
    except (OSError, subprocess.SubprocessError, ValueError, KeyError, TypeError) as exc:
        parser.exit(1, f"D3D12 trace failed. {exc}\n")


if __name__ == "__main__":
    main()
