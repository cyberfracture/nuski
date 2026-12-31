#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Build isolated probes, verify their output and collect local frame times."""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import tempfile

import benchmark_desktop as desktop

ROOT = Path(__file__).resolve().parents[1]
NAMES = ("nuski", "qt", "slint", "imgui", "tauri")
BACKENDS = ("SoftwareBackend / RGBA8", "QPainter / QImage", "Slint software / RGBA",
            "ImDrawData / opaque quad CPU backend", "WebView / Canvas 2D + readback")
# FNV-1a of the complete RGBA surface for phases 0 and 1. Independently
# reconstructed by tests/test_comparison.py, never derived from the fastest probe.
PIXELS = {"tiles": [3736620485, 2427547077], "bars": [1397201637, 3149860197],
          "dense": [748260805, 2252090821]}
SCHEMA = "nuski.offscreen.v1"
SUFFIX = ".exe" if os.name == "nt" else ""


def build(args, names):
    directory, jobs = args.build_dir, str(args.jobs)
    run = lambda *cmd: subprocess.run(cmd, cwd=ROOT, check=True)
    configure = ("cmake", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release")
    run(*configure, "-S", ROOT, "-B", directory, "-DNUSKI_BUILD_TESTS=ON", "-DNUSKI_INSTALL=ON",
        "-DNUSKI_SANITIZERS=OFF", "-DNUSKI_NATIVE=OFF", "-DNUSKI_BUILD_GALLERY=ON", "-DNUSKI_D3D12_PROBE=OFF")
    targets = ["compare-nuski", "nuski_bench"]
    if args.internal:
        targets.append("bench_nuski")
    run("cmake", "--build", directory, "--parallel", jobs, "--target", *targets)
    if {"qt", "imgui"}.intersection(names):
        options = [f"-DWITH_{name.upper()}={'ON' if name in names else 'OFF'}" for name in ("qt", "imgui")]
        options.append("-DDESKTOP=" + ("ON" if args.suite == "desktop" else "OFF"))
        run(*configure, "-S", ROOT / "benchmarks/peers", "-B", directory / "peers", *options)
        run("cmake", "--build", directory / "peers", "--parallel", jobs)
    build_rust(run, args, names)


def build_rust(run, args, names):
    directory, jobs = args.build_dir, str(args.jobs)
    rust = [f"--package=compare-{name}" for name in names if name in ("slint", "tauri")]
    if "slint" in names and args.suite == "desktop":
        rust.append("--features=compare-slint/desktop")
    if rust:
        run("cargo", "build", "--locked", "--release", "-j", jobs, "--manifest-path",
            ROOT / "benchmarks/Cargo.toml", "--target-dir", directory / "cargo", *rust)


def executable(directory, name, suite="offscreen"):
    folder = {"nuski": ".", "qt": "peers", "imgui": "peers"}.get(name, "cargo/release")
    prefix = "desktop-" if suite == "desktop" and name not in ("slint", "tauri") else "compare-"
    return directory / folder / (prefix + name + SUFFIX)


def cpu():
    if sys.platform == "darwin":
        return subprocess.check_output(["sysctl", "-n", "machdep.cpu.brand_string"], text=True).strip()
    if sys.platform == "win32":
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
            return winreg.QueryValueEx(key, "ProcessorNameString")[0].strip()
    info = Path("/proc/cpuinfo")
    if info.exists():
        for line in info.read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    return platform.processor() or platform.machine()


def source_digest():
    """Include the measured source and lockfile. Ignore generated files and reports."""
    files = [ROOT / "CMakeLists.txt", ROOT / "tests/bench_nuski.cpp", ROOT / "tests/bench_allocations.cpp"]
    files.extend([ROOT / "scripts" / name for name in ("benchmark.py", "benchmark_desktop.py", "benchmark_metal.py", "benchmark_d3d12.py")])
    files.append(ROOT / "tests/bench.cmake")
    extensions = {".h", ".cpp", ".mm", ".toml", ".lock", ".rs", ".html", ".js", ".txt", ".json",
                  ".css", ".metal", ".hlsl", ".frag", ".vert", ".inc", ".in", ".cmake"}
    for directory in ("include/nuski", "src", "benchmarks"):
        for path in (ROOT / directory).rglob("*"):
            if {"gen", "target", "results", "workbench"}.intersection(path.relative_to(ROOT).parts):
                continue
            if path.is_file() and path.suffix in extensions:
                files.append(path)
    sha = hashlib.sha256()
    for path in sorted(files, key=lambda item: item.relative_to(ROOT).as_posix()):
        sha.update(path.relative_to(ROOT).as_posix().encode() + b"\0")
        sha.update(hashlib.sha256(path.read_bytes().replace(b"\r\n", b"\n")).digest())
    return sha.hexdigest()


def system_info(directory, names):
    sdk = json.loads((directory / "nuski-sdk.json").read_text())
    if sdk["configuration"] != "Release":
        raise ValueError("Use a Release build for comparison")
    os_version = {"Darwin": platform.mac_ver()[0], "Windows": platform.version()}
    info = dict(system=platform.system(), osVersion=os_version.get(platform.system(), platform.release()),
                arch=platform.machine(), cpu=cpu(), threads=os.cpu_count(), compiler=sdk["compiler"],
                nuskiLto=sdk["lto"], nuskiVersion=sdk["version"])
    if {"slint", "tauri"}.intersection(names):
        info["rust"] = subprocess.check_output(["rustc", "--version"], text=True).strip()
    return info


def validate(scene, data):
    if data.get("pixels") != PIXELS[scene]:
        raise ValueError(f"{scene} pixel mismatch {data.get('pixels')}")
    values = data["us"]
    if len(values) != 25 or any(type(x) not in (float, int) or not 0 < x < 1e9 for x in values):
        raise ValueError(f"{scene} expected 25 finite positive samples")
    return values


def summarize(values):
    ordered = sorted(values)
    return {"p50": statistics.median(ordered), "p95": ordered[math.ceil(.95 * len(ordered)) - 1],
            "us": values}


def run_probe(binary):
    result = subprocess.run([binary], stdout=subprocess.PIPE, timeout=180, check=True)
    return json.loads(result.stdout)


def collect(directory, names, rounds):
    rows = {}
    for turn in range(rounds):
        start = turn % len(names)
        for name in names[start:] + names[:start]:
            print(f"Round {turn + 1}/{rounds}  {name}", flush=True)
            data = run_probe(executable(directory, name))
            row = rows.setdefault(name, dict(version=data["version"], backend=BACKENDS[NAMES.index(name)],
                                             webview=data.get("webview", ""), samples={key: [] for key in PIXELS}))
            if (row["version"], row["webview"]) != (data["version"], data.get("webview", "")):
                raise ValueError(f"{name} version changed between rounds")
            for key in PIXELS:
                row["samples"][key].extend(validate(key, data.get("scenes", data)[key]))
    for row in rows.values():
        row["samples"] = {key: summarize(values) for key, values in row["samples"].items()}
    return rows


def write_report(path, report):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as output:
        output.write((json.dumps(report, indent=2, allow_nan=False) + "\n").encode())
    try:
        os.replace(output.name, path)
    finally:
        Path(output.name).unlink(missing_ok=True)


def check_build(args, files):
    stamp = args.build_dir / (args.suite + "-build.json")
    if stamp.is_file():
        build_info = json.loads(stamp.read_bytes())
        if build_info["sourceSha256"] != source_digest():
            raise ValueError("Benchmark sources changed. Rebuild before --run-only.")
        for name, path in files.items():
            if build_info["binaries"].get(name) != hashlib.sha256(path.read_bytes()).hexdigest():
                raise ValueError(f"Rebuild {name} with the {args.suite} suite")
    return stamp.is_file()


def desktop_report(args, names):
    files = {key: executable(args.build_dir, key, "desktop") for key in names}
    verified = check_build(args, files)
    report = desktop.collect(files, args.rounds, args.refresh_hz)
    report["verifiedBuild"] = verified
    if "adapterId" in report["rows"]["nuski"]:
        report["gpuPreference"] = os.environ.get("NUSKI_D3D12_GPU", "default")
    return report


def record_build(args, names):
    digest = source_digest()
    suites = ("desktop", "offscreen") if args.suite == "desktop" else ("offscreen",)
    for suite in suites:
        binaries = {name: hashlib.sha256(executable(args.build_dir, name, suite).read_bytes()).hexdigest()
                    for name in names}
        write_report(args.build_dir / (suite + "-build.json"), dict(sourceSha256=digest, binaries=binaries))


def offscreen_report(args, names):
    files = {key: executable(args.build_dir, key) for key in names}
    verified = check_build(args, files)
    rows = collect(args.build_dir, names, args.rounds)
    for name, row in rows.items():
        row["binarySha256"] = hashlib.sha256(files[name].read_bytes()).hexdigest()
    return dict(schema=SCHEMA, verifiedBuild=verified, size=[960, 600], warmupBatches=5, framesPerBatch=16,
                batchesPerRound=25, pixels=PIXELS, order=names, rows=rows)


def measure(args, names):
    directory = args.build_dir
    digest = source_digest()
    info = system_info(directory, names)
    start = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds")
    report = desktop_report(args, names) if args.suite == "desktop" else offscreen_report(args, names)
    report.update(utc=start, sourceSha256=digest, host=info, rounds=args.rounds)
    if report["rows"]["nuski"]["version"] != info["nuskiVersion"]:
        raise ValueError("Nuski build version mismatch")
    if args.internal:
        internal = run_probe(directory / ("bench_nuski" + SUFFIX))
        if internal["mode"] != "benchmark":
            raise ValueError("Expected the full Nuski microbenchmark run")
        report["internal"] = internal["benchmarks"]
    for name, row in report["rows"].items():
        values = [f"{key} {value['p50']:.1f}/{value['p95']:.1f}" for key, value in row["samples"].items()]
        print(name, row["version"], *values, "(p50/p95 us)")
    if source_digest() != digest:
        raise ValueError("Sources changed during measurement. Retry on a stable checkout.")
    write_report(args.output, report)
    print("Saved", args.output)


def parse(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/compare")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--suite", choices=("desktop", "offscreen"), default="desktop",
                        help="Visible desktop cadence (default) or CPU-readable pixel diagnostics")
    parser.add_argument("--refresh-hz", type=float, help="Fixed monitor rate for the 1.5-period threshold")
    parser.add_argument("--gpu", choices=desktop.GPU_PREFERENCES,
                        help="Windows Direct3D adapter preference for Nuski and Qt")
    parser.add_argument("--jobs", type=int, default=min(6, os.cpu_count() or 1))
    parser.add_argument("--rounds", type=int, default=5)
    peers = parser.add_mutually_exclusive_group()
    peers.add_argument("--all", action="store_true", help="Build and require all four peers")
    peers.add_argument("--with", dest="peers", nargs="+", choices=NAMES[1:], default=[])
    peers.add_argument("--available", action="store_true", help="Run existing local probes only")
    parser.add_argument("--internal", action="store_true", help="Also record bench_nuski separately")
    parser.add_argument("--run-only", action="store_true")
    parser.add_argument("--build-only", action="store_true")
    args = parser.parse_args(argv)
    validate_options(parser, args)
    args.build_dir = args.build_dir.resolve()
    filename = "desktop.json" if args.suite == "desktop" else "comparison.json"
    args.output = args.output or args.build_dir / filename
    return args


def validate_options(parser, args):
    if not 1 <= args.rounds <= 20 or args.jobs < 1:
        parser.error("Expected 1..20 rounds and positive jobs")
    if args.build_only and (args.available or args.run_only):
        parser.error("Cannot combine --build-only and --run-only/--available")
    validate_display(parser, args)


def validate_display(parser, args):
    if args.gpu and (sys.platform != "win32" or args.suite != "desktop"):
        parser.error("--gpu requires the Windows desktop suite")
    if args.refresh_hz is not None and (args.suite != "desktop" or not 1 <= args.refresh_hz <= 1000):
        parser.error("--refresh-hz requires desktop and a rate from 1 to 1000")


def available(args):
    names = [name for name in NAMES if executable(args.build_dir, name, args.suite).is_file()]
    stamp = args.build_dir / (args.suite + "-build.json")
    if stamp.is_file():
        binaries = json.loads(stamp.read_bytes())["binaries"]
        names = [key for key in NAMES if key in binaries]
        if not isinstance(binaries, dict) or len(names) != len(binaries):
            raise ValueError("Unexpected probe in build manifest")
    if "nuski" not in names:
        raise ValueError("Build the Nuski probe before measuring")
    return names


def main(argv=None):
    args = parse(argv)
    if args.gpu:
        os.environ["NUSKI_D3D12_GPU"] = args.gpu
    names = [x for x in NAMES if args.all or x == "nuski" or x in args.peers]
    if args.available:
        names = available(args)
    elif not args.run_only:
        build(args, names)
        record_build(args, names)
    if not args.build_only:
        measure(args, names)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError, subprocess.SubprocessError) as error:
        sys.exit(f"Benchmark failed. {error}")
