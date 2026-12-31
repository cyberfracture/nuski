# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Visible window probes. Intervals are observations of each toolkit's own event loop."""
import ctypes
import functools
import hashlib
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
import threading
import time

SCHEMA = "nuski.desktop.v1"
KEYS = ("tiles", "bars", "dense")
WARM = 24
COUNT = 120
GPU_PREFERENCES = ("minimum-power", "high-performance")
ENDPOINTS = {"nuski": "onFrame after GPU submission", "qt": "Qt Quick frameSwapped on GUI thread",
             "imgui": "GLFW swap return", "slint": "AfterRendering", "tauri": "requestAnimationFrame after canvas draw"}
APIS = {"nuski": {"Metal", "D3D12", "Vulkan"}, "qt": {"Metal", "D3D11", "D3D12", "OpenGL", "Vulkan"},
        "imgui": {"OpenGL"}, "slint": {"OpenGL"}, "tauri": {"Canvas2D"}}
LABELS = {"nuski": "Nuski", "qt": "Qt Quick", "slint": "FemtoVG", "imgui": "GLFW", "tauri": "WebView"}


def process_windows(pid):
    from ctypes import wintypes as win
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.restype = win.HANDLE
    handle = win.HANDLE(kernel.OpenProcess(0x410, False, pid))
    if not handle:
        raise OSError("OpenProcess failed")
    try:
        counters = (ctypes.c_uint64 * 4)()
        if not kernel.GetProcessTimes(handle, *(ctypes.byref(counters, n * 8) for n in range(4))):
            raise OSError("GetProcessTimes failed")
        # PROCESS_MEMORY_COUNTERS starts with two DWORDs, peak working set and working set.
        memory = (ctypes.c_size_t * 10)()
        if not ctypes.WinDLL("psapi").GetProcessMemoryInfo(handle, memory, ctypes.sizeof(memory)):
            raise OSError("GetProcessMemoryInfo failed")
        return (counters[2] + counters[3]) / 1e7, memory[8 // ctypes.sizeof(ctypes.c_size_t) + 1]
    finally:
        kernel.CloseHandle(handle)


@functools.lru_cache(maxsize=1)
def mac_ticks_per_second():
    # PROC_PIDTASKINFO reports native Mach ticks, including under translation.
    # Query the hardware frequency once, without launching a subprocess.
    ticks = ctypes.c_uint64()
    length = ctypes.c_size_t(ctypes.sizeof(ticks))
    result = ctypes.CDLL(None).sysctlbyname(b"hw.tbfrequency", ctypes.byref(ticks),
                                           ctypes.byref(length), None, 0)
    if result or not ticks.value:
        raise OSError("Missing hardware timebase")
    return ticks.value


def process_sample(pid):
    if sys.platform == "win32":
        return process_windows(pid)
    if sys.platform == "darwin":
        # PROC_PIDTASKINFO begins with virtual bytes, resident bytes and user/system ticks.
        data = (ctypes.c_uint64 * 12)()
        size = ctypes.CDLL("/usr/lib/libproc.dylib").proc_pidinfo(pid, 4, 0, data, ctypes.sizeof(data))
        if size < 32:
            raise OSError("proc_pidinfo unavailable")
        return (data[2] + data[3]) / mac_ticks_per_second(), data[1]
    fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    return ((int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK"),
            int(fields[21]) * os.sysconf("SC_PAGESIZE"))


def snapshot(pid):
    try:
        cpu, rss = process_sample(pid)
        return time.perf_counter(), cpu, rss
    except OSError:
        return None


def resources(first, idle, end):
    if not all((first, idle, end)):
        return {}
    if not first[0] < idle[0] < end[0] or not first[1] <= idle[1] <= end[1]:
        return {}
    return dict(activeCpuMs=(idle[1] - first[1]) * 1000, activeWallMs=(idle[0] - first[0]) * 1000,
                rssBytes=idle[2], idleCpuMs=(end[1] - idle[1]) * 1000, idleWallMs=(end[0] - idle[0]) * 1000)


def read_probe(proc, start):
    marker = proc.stdout.readline().strip()
    if marker != b"first":
        raise ValueError(f"Missing first-frame marker. Check display access and graphics backend. {marker[:240]!r}")
    first_ms = (time.perf_counter() - start) * 1000
    first = snapshot(proc.pid)
    if proc.stdout.readline().strip() != b"idle":
        raise ValueError("Incomplete desktop sequence or invalid surface")
    idle = snapshot(proc.pid)
    time.sleep(1)
    end = snapshot(proc.pid)
    data = proc.stdout.read()
    if proc.wait():
        raise ValueError(f"Desktop probe exited with code {proc.returncode}")
    return json.loads(data), dict(firstCallbackMs=first_ms, **resources(first, idle, end))


def launch(path):
    start = time.perf_counter()
    with subprocess.Popen([path, "--desktop"], stdout=subprocess.PIPE) as proc:
        timeout = threading.Timer(75, proc.kill)
        timeout.start()
        try:
            return read_probe(proc, start)
        finally:
            timeout.cancel()
            if proc.poll() is None:
                proc.kill()


def summarize(values, hz):
    ordered = sorted(values)
    result = dict(us=values, p50=statistics.median(ordered), p95=ordered[math.ceil(.95 * len(ordered)) - 1],
                  p99=ordered[math.ceil(.99 * len(ordered)) - 1], maxUs=ordered[-1],
                  callbacksPerSecond=1e6 / statistics.mean(values))
    if hz:
        result["longIntervals"] = sum(value > 1.5e6 / hz for value in values)
    return result


def validate_size(size):
    if len(size) != 2 or any(type(v) is not int or not 0 < v <= 16384 for v in size):
        raise ValueError("Invalid physical viewport")
    if abs(size[0] - 1.6 * size[1]) > 2:
        raise ValueError("Wrong viewport aspect ratio")


def validate(data):
    validate_size(data["size"])
    if data["frames"] != len(KEYS) * (WARM + COUNT) or set(data["scenes"]) != set(KEYS):
        raise ValueError("Incomplete desktop scenes")
    for values in data["scenes"].values():
        if len(values) != COUNT or any(type(x) not in (int, float) or not 0 < x < 75e6 for x in values):
            raise ValueError("Expected 120 positive finite individual intervals")


def requested_pacing(name, api):
    if name == "nuski" and api == "D3D12":
        return "DXGI interval 0"
    if name == "qt" and os.environ.get("QSG_NO_VSYNC") == "1":
        return "QSG_NO_VSYNC=1"
    if name == "imgui":
        return "GLFW interval 1"
    if name == "tauri":
        return "requestAnimationFrame"
    return "toolkit default"


def direct3d_device(data):
    luid = data.get("adapterId")
    device = data.get("device")
    if not isinstance(luid, str) or not luid.isdecimal() or not 0 < int(luid) < 2**64:
        raise ValueError("Missing Direct3D adapter ID. Rebuild the desktop probes.")
    if not isinstance(device, str) or not device.strip():
        raise ValueError("Missing Direct3D hardware adapter name")
    return dict(adapterId=luid, device=device)


def probe_identity(rows, name, data):
    api = data["backend"]
    if api not in APIS[name] or not data["version"]:
        raise ValueError(f"Unexpected {name} backend or version. Got {api}")
    identity = dict(version=data["version"], backend=f"{LABELS[name]} / {api}", api=api,
                    endpoint=ENDPOINTS[name], requestedPacing=requested_pacing(name, api),
                    webview=data.get("webview", ""), size=data["size"])
    if api in ("D3D11", "D3D12"):
        hardware = direct3d_device(data)
        identity.update(hardware)
        if name == "qt" and direct3d_device(rows["nuski"]) != hardware:
            raise ValueError("Nuski and Qt used different adapters. Select the same GPU with --gpu.")
    return identity


def append(rows, name, data, counters):
    if name == "tauri":
        data = dict(data["scenes"], version=data["version"], webview=data["webview"])
    validate(data)
    identity = probe_identity(rows, name, data)
    row = rows.setdefault(name, dict(**identity, process=[], samples={k: [] for k in KEYS}))
    if any(row[k] != v for k, v in identity.items()):
        raise ValueError(f"{name} backend, runtime or surface changed")
    if rows["nuski"]["size"] != data["size"]:
        raise ValueError("Desktop framebuffers differ. Check monitor and display scaling.")
    row["process"].append(counters)
    for key in KEYS:
        row["samples"][key].extend(data["scenes"][key])


def collect(paths, rounds, hz):
    rows = {}
    names = list(paths)
    for turn in range(rounds):
        start = turn % len(names)
        for name in names[start:] + names[:start]:
            print(f"Desktop {turn + 1}/{rounds}  {name}", flush=True)
            data, counters = launch(paths[name])
            append(rows, name, data, counters)
    for name, row in rows.items():
        row["samples"] = {key: summarize(values, hz) for key, values in row["samples"].items()}
        row["binarySha256"] = hashlib.sha256(paths[name].read_bytes()).hexdigest()
    return dict(schema=SCHEMA, logicalSize=[960, 600], size=rows["nuski"]["size"], refreshHz=hz,
                warmupFrames=WARM, framesPerScene=COUNT, order=names, rows=rows)
