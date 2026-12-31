#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Measure repeated D3D12 cycles in one window. Build the probe in a temporary source copy."""

import argparse
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import benchmark
import benchmark_desktop as desktop

ROOT = Path(__file__).resolve().parents[1]
PATCH = ROOT / "scripts/continuous-probe.patch"
SCHEMA = "nuski.continuous.v1"
CYCLES = 8
PHASES = 144
COUNT = CYCLES * PHASES * 3


def patch_bytes():
    return PATCH.read_bytes().replace(b"\r\n", b"\n")


def schedule():
    for turn in range(3):
        for order in range(3):
            for pid in range(2):
                for flip in range(2):
                    gpu = desktop.GPU_PREFERENCES[(turn + pid) % 2]
                    yield gpu, (turn + order) % 3, 350 * ((turn + order + flip) % 2)


def launch_record(index, rotation, delay, values):
    if len(values) != COUNT - 1 or any(type(x) not in (int, float) or not 0 < x < 75e6 for x in values):
        raise ValueError("Expected a positive interval for every callback after the first")
    return dict(launch=index, rotation=rotation, delayMs=delay, intervalsUs=values)


def decode(stdout, index, rotation, delay):
    lines = stdout.splitlines()
    info = json.loads(next(x for x in lines if x.startswith("{")))
    if info["backend"] != "D3D12" or info["frames"] != COUNT:
        raise ValueError("Incomplete continuous D3D12 run")
    desktop.validate_size(info["size"])
    device = desktop.direct3d_device(info)
    device.update(size=info["size"], version=info["version"])
    stamps = [float(x.split()[1]) for x in lines if x.startswith("OBS ")]
    intervals = [round(b - a, 4) for a, b in zip(stamps, stamps[1:])]
    return device, launch_record(index, rotation, delay, intervals)


def collect(exe, choices):
    devices = {}
    launches = {key: [] for key in choices}
    for i, (gpu, rotation, delay) in enumerate(schedule(), 1):
        if gpu not in choices:
            continue
        print(f"Launch {i}  {gpu}  {desktop.KEYS[rotation]} first  {delay} ms delay", flush=True)
        output = subprocess.check_output([exe, str(rotation), str(int(delay > 0))],
                                         env=dict(os.environ, NUSKI_D3D12_GPU=gpu), timeout=50, encoding="utf8")
        identity, entry = decode(output, i, rotation, delay)
        if devices.setdefault(gpu, identity) != identity:
            raise ValueError("Adapter, size or version changed")
        launches[gpu].append(entry)
    return devices, launches


def verify_schedule(gpu, launches):
    expected = [(i, r, d) for i, (g, r, d) in enumerate(schedule(), 1) if g == gpu]
    actual = [(item["launch"], item["rotation"], item["delayMs"]) for item in launches]
    if not expected or actual != expected:
        raise ValueError("Incomplete launch schedule")
    for item in launches:
        launch_record(item["launch"], item["rotation"], item["delayMs"], item["intervalsUs"])


def verify(data):
    protocol = ("schema", "logicalSize", "cycles", "framesPerScene", "warmupFrames", "rounds", "api")
    if tuple(data[key] for key in protocol) != (SCHEMA, [960, 600], CYCLES, PHASES, 0, 18, "D3D12"):
        raise ValueError("Unexpected continuous D3D12 protocol")
    desktop.validate_size(data["size"])
    desktop.direct3d_device(data)
    if not 1 <= data["refreshHz"] <= 1000 or data["version"] != data["host"]["nuskiVersion"]:
        raise ValueError("Invalid continuous run metadata")
    if data["patchSha256"] != hashlib.sha256(patch_bytes()).hexdigest():
        raise ValueError("Different continuous probe patch")
    for name in ("baseSourceSha256", "binarySha256"):
        if len(bytes.fromhex(data[name])) != 32:
            raise ValueError("Invalid continuous run fingerprint")
    verify_schedule(data["gpuPreference"], data["launches"])


def report(metadata, gpu, identity, launches):
    data = dict(schema=SCHEMA, logicalSize=[960, 600], cycles=CYCLES, framesPerScene=PHASES, warmupFrames=0,
                rounds=len(launches), api="D3D12", gpuPreference=gpu, launches=launches, **identity, **metadata)
    verify(data)
    return data


def save(path, data):
    # Preserve raw intervals in launch order, with one line per launch.
    path.parent.mkdir(exist_ok=True, parents=True)
    body = json.dumps(data, separators=(",", ":"), allow_nan=False).replace('},{"launch"', '},\n{"launch"')
    path.write_text(body + "\n", encoding="utf8")


def stage(folder):
    for name in ("CMakeLists.txt", "cmake", "include", "src", "tests", "scripts", "examples", "benchmarks",
                 "docs", "LICENSE", "LICENSING.md", "COMMERCIAL-LICENSE.md", "LICENSES"):
        source = ROOT / name
        if source.is_dir():
            shutil.copytree(source, folder / name, ignore=shutil.ignore_patterns("target", "gen", "__pycache__"))
        elif source.is_file():
            shutil.copy2(source, folder / name)
    for name in ("cadence.h", "nuski.cpp"):
        path = folder / "benchmarks/desktop" / name
        path.write_bytes(path.read_bytes().replace(b"\r\n", b"\n"))
    subprocess.run(["git", "apply", "--whitespace=nowarn", "-"], cwd=folder, input=patch_bytes(), check=True)
    if b"constexpr int cycles = 8;" not in (folder / "benchmarks/desktop/cadence.h").read_bytes():
        raise ValueError("The continuous probe patch did not apply")


def run(args, folder):
    base = benchmark.source_digest()
    stage(folder)
    build = folder / "build"
    subprocess.run(["cmake", "-S", folder, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                    "-DNUSKI_REQUIRE_LTO=ON"], check=True)
    subprocess.run(["cmake", "--build", build, "--parallel", str(args.jobs), "--target", "desktop-nuski"], check=True)
    exe = build / "desktop-nuski.exe"
    now = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds")
    metadata = dict(utc=now, host=benchmark.system_info(build, ["nuski"]), refreshHz=args.refresh_hz,
                    baseSourceSha256=base, binarySha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                    patchSha256=hashlib.sha256(patch_bytes()).hexdigest())
    choices = desktop.GPU_PREFERENCES if args.gpu == "both" else [args.gpu]
    devices, launches = collect(exe, choices)
    if base != benchmark.source_digest() or metadata["binarySha256"] != hashlib.sha256(exe.read_bytes()).hexdigest():
        raise ValueError("Benchmark sources or executable changed")
    for key in choices:
        path = args.output_dir / f"{key}-continuous.json"
        save(path, report(metadata, key, devices[key], launches[key]))
        print(f"Saved {path}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gpu", choices=(*desktop.GPU_PREFERENCES, "both"), default="minimum-power")
    parser.add_argument("--refresh-hz", required=True, type=float)
    parser.add_argument("--output-dir", type=Path, default=ROOT / "build/continuous")
    parser.add_argument("--jobs", type=int, default=6)
    args = parser.parse_args()
    if sys.platform != "win32":
        parser.error("Use a signed-in Windows desktop to collect D3D12 intervals")
    if not math.isfinite(args.refresh_hz) or not 1 <= args.refresh_hz <= 1000 or args.jobs < 1:
        parser.error("Check the display rate and job count")
    with tempfile.TemporaryDirectory(prefix="nuski-continuous-") as directory:
        run(args, Path(directory))


if __name__ == "__main__":
    main()
