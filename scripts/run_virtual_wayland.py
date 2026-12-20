#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Run a Wayland/Vulkan test inside a fully isolated private virtual kwin_wayland session."""

import os
import signal
import subprocess
import sys
import tempfile
import time

STRIP_ENV_KEYS = (
    "DISPLAY",
    "WAYLAND_DISPLAY",
    "DBUS_SESSION_BUS_ADDRESS",
    "DBUS_SESSION_BUS_PID",
    "DBUS_SESSION_BUS_WINDOWID",
    "SESSION_MANAGER",
    "KDE_FULL_SESSION",
    "KDE_SESSION_UID",
    "KDE_SESSION_VERSION",
    "XDG_SESSION_ID",
    "XDG_SEAT",
    "XDG_VTNR",
)


def make_isolated_env(base_dir: str) -> tuple[dict[str, str], str]:
    env = os.environ.copy()
    for key in STRIP_ENV_KEYS:
        env.pop(key, None)
    subdirs = {
        "HOME": "home",
        "XDG_RUNTIME_DIR": "runtime",
        "XDG_CONFIG_HOME": "config",
        "XDG_DATA_HOME": "data",
        "XDG_STATE_HOME": "state",
        "XDG_CACHE_HOME": "cache",
    }
    for key, name in subdirs.items():
        path = os.path.join(base_dir, name)
        os.makedirs(path, mode=0o700, exist_ok=True)
        os.chmod(path, 0o700)
        env[key] = path
    return env, env["XDG_RUNTIME_DIR"]


def wait_for_socket(sock_path: str, proc: subprocess.Popen, timeout_s: float) -> bool:
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if os.path.exists(sock_path):
            return True
        if proc.poll() is not None:
            return False
        time.sleep(0.05)
    return os.path.exists(sock_path)


def terminate_group(proc: subprocess.Popen) -> None:
    try:
        os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
    except ProcessLookupError:
        return
    try:
        proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait(timeout=2)


def run_in_virtual_kwin(argv: list[str], base_dir: str) -> int:
    env, runtime_dir = make_isolated_env(base_dir)
    sock = f"nuski-virt-{os.getpid()}"
    sock_path = os.path.join(runtime_dir, sock)
    kwin_cmd = [
        "dbus-run-session", "--",
        "kwin_wayland", "--virtual", "--socket", sock,
        "--no-lockscreen", "--no-global-shortcuts", "--xwayland",
    ]
    kwin = subprocess.Popen(
        kwin_cmd,
        env=env,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        start_new_session=True,
    )
    try:
        if not wait_for_socket(sock_path, kwin, 10.0):
            err = kwin.stderr.read().decode(errors="replace") if kwin.stderr else ""
            print(f"kwin_wayland --virtual failed: {err[:400]}", file=sys.stderr)
            return 3
        child_env = env.copy()
        child_env["WAYLAND_DISPLAY"] = sock
        return subprocess.call(argv, env=child_env)
    finally:
        terminate_group(kwin)


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: run_virtual_wayland.py <command> [args...]", file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory(prefix="nuski-kwin-") as tmpdir:
        return run_in_virtual_kwin(sys.argv[1:], tmpdir)


if __name__ == "__main__":
    sys.exit(main())
