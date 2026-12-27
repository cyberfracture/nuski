# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Check X11 frames and mixed Wayland/X11 selection in a private Xvfb session."""

import ctypes
import os
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time

if __package__:
    from .test_wayland_input import XDG, check_frame, run_client, words
else:
    from test_wayland_input import XDG, check_frame, run_client, words


def wait_for_manager(wm):
    # Openbox advertises its root properties before it is ready to process
    # requests to map new windows. Its startup command runs after that point.
    ready = os.path.join(os.environ["HOME"], "manager-ready")
    deadline = time.monotonic() + 10
    while wm.poll() is None and time.monotonic() < deadline:
        if os.path.isfile(ready):
            return
        time.sleep(0.05)
    raise RuntimeError("Openbox did not claim the private X11 display")


def frame_extents(window):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        prop = subprocess.check_output(["xprop", "-id", hex(window), "_NET_FRAME_EXTENTS"], timeout=3)
        if b"(CARDINAL)" in prop:
            return tuple(int(value) for value in prop.split(b"=")[1].split(b","))
        time.sleep(0.05)
    raise RuntimeError(f"No frame extents on window {window}")


def read_properties(window, *fields):
    # Leave room for the icon and its two size words when Xlib uses 64-bit longs.
    output = subprocess.check_output([
        "xprop", "-id", hex(window), "-len", str(256 * 1024), *fields,
    ], timeout=3)
    properties = {}
    for line in output.splitlines():
        key, separator, values = line.partition(b" = ")
        if separator:
            properties[key] = [int(value) for value in values.split(b",")]
    return properties


def check_identity(window, pid, app_id):
    # Inspect the raw bytes so both WM_CLASS terminators are checked.
    properties = read_properties(window, "8c", "WM_CLASS", "32c", "_NET_WM_PID", "8c", "WM_CLIENT_MACHINE")
    if properties.get(b"WM_CLASS(STRING)") != list((app_id + b"\0") * 2):
        raise AssertionError("Incorrect X11 instance or class")
    if properties.get(b"_NET_WM_PID(CARDINAL)") != [pid]:
        raise AssertionError("Incorrect X11 client process")
    if properties.get(b"WM_CLIENT_MACHINE(STRING)") != list(os.fsencode(socket.gethostname())):
        raise AssertionError("Incorrect X11 client machine")


def check_icon(window):
    words = read_properties(window, "32c", "_NET_WM_ICON").get(b"_NET_WM_ICON(CARDINAL)", [])
    if words != [128, 128, 0x40102030] + [0] * (128 * 128 - 2) + [0x7F000000]:
        raise AssertionError(f"Incorrect X11 icon ({len(words)} words, first {words[:3]}, last {words[-1:]})")


def check_managed_frames(binary):
    with subprocess.Popen([binary, "--x11-system"], stdout=subprocess.PIPE, stdin=subprocess.PIPE) as client:
        try:
            if not select.select([client.stdout], [], [], 10)[0]:
                raise TimeoutError("Waiting for X11 window IDs")
            normal, bare = map(int, client.stdout.readline().split())
            framed, unframed = frame_extents(normal), frame_extents(bare)
            print("Openbox frame extents (left, right, top, bottom)", framed, unframed, flush=True)
            if framed[2] <= framed[3] or unframed != (0, 0, 0, 0):
                raise AssertionError("Expected one title bar and one frameless window")
            check_identity(normal, client.pid, b"nuski")
            check_identity(bare, client.pid, b"org.nuski.FrameProbe")
            check_icon(bare)
            client.communicate(b"\n", timeout=5)
            if client.returncode:
                raise RuntimeError(f"X11 client failed with {client.returncode}")
        finally:
            if client.poll() is None:
                client.kill()


def decline_frame(display):
    if display.until("xdg_frame", 1) != words(2):
        raise AssertionError("Expected a server frame request")
    display.until("wl_surface", 6)
    display.send("xdg_frame", 0, words(1))
    display.send("xdg_toplevel", 0, words(0, 0, 0))
    display.send("xdg_surface", 0, words(1))


def mixed(binary, option, scenario, services=()):
    print(option, services, flush=True)
    if run_client(binary, option, scenario, services, x11=os.environ["DISPLAY"]):
        raise AssertionError(f"Unexpected display selection for {option}, {services}")


def exercise(binary):
    # Without a window manager, moving to X11 cannot provide a system frame.
    subprocess.run([binary, "--x11-client"], check=True, timeout=10)
    mixed(binary, "--wayland-frame", lambda d: check_frame(d, 0, 0, "client"))
    with subprocess.Popen(["openbox", "--sm-disable", "--startup", "touch manager-ready"],
                          cwd=os.environ["HOME"]) as wm:
        try:
            wait_for_manager(wm)
            check_managed_frames(binary)
            subprocess.run([binary, "--x11-maximized"], check=True, timeout=10)
            mixed(binary, "--x11-system", lambda d: d.until("wl_surface", 6))
            mixed(binary, "--x11-system", decline_frame, (XDG,))
            mixed(binary, "--wayland-frame", lambda d: check_frame(d, 2, 2, "system"), (XDG,))
            mixed(binary, "--wayland-bare", lambda d: check_frame(d, 0, 0, "none"))
        finally:
            wm.terminate()


def main(binary):
    missing = [name for name in ("Xvfb", "xvfb-run", "xauth", "xprop", "openbox") if not shutil.which(name)]
    if missing:
        print("X11 frame tests need " + ", ".join(missing))
        return 77
    try:
        ctypes.CDLL("libwayland-client.so.0")
        ctypes.CDLL("libxcb.so.1")
    except OSError as exc:
        print(exc)
        return 77
    with tempfile.TemporaryDirectory() as home:
        # Xvfb can reset GLX on the last disconnect and reopen the Mesa cache
        # after xvfb-run returns. Keep this display alive between clients.
        env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home, XDG_CACHE_HOME=home,
                   DBUS_SESSION_BUS_ADDRESS="", WAYLAND_DISPLAY="", NUSKI_PRIVATE_X11="1",
                   MESA_SHADER_CACHE_DISABLE="true")
        env.pop("WAYLAND_SOCKET", None)
        env.pop("DISPLAY", None)
        subprocess.run(["xvfb-run", "-a", "-s", "-screen 0 1280x1024x24 -noreset",
                        sys.executable, __file__, binary, "--private"], check=True, env=env)


if __name__ == "__main__":
    if sys.argv[2:] == ["--private"] and os.environ.get("NUSKI_PRIVATE_X11") == "1":
        exercise(sys.argv[1])
    else:
        sys.exit(main(sys.argv[1]))
