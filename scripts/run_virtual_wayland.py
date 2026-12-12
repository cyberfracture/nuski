#!/usr/bin/env python3
"""Run a Wayland/Vulkan test command inside an isolated invisible virtual kwin_wayland session."""

import os
import signal
import subprocess
import sys
import tempfile
import time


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


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: run_virtual_wayland.py <command> [args...]", file=sys.stderr)
        return 2
    sock = f"nuski-virt-{os.getpid()}"
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    runtime_dir = env.get("XDG_RUNTIME_DIR") or tempfile.mkdtemp(prefix="nuski-rt-")
    env["XDG_RUNTIME_DIR"] = runtime_dir
    sock_path = os.path.join(runtime_dir, sock)
    kwin = subprocess.Popen(
        ["kwin_wayland", "--virtual", "--socket", sock,
         "--no-lockscreen", "--no-global-shortcuts", "--xwayland"],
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
        return subprocess.call(sys.argv[1:], env=child_env)
    finally:
        terminate_group(kwin)


if __name__ == "__main__":
    sys.exit(main())
