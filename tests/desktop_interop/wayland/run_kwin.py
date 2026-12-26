#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Exercise Wayland scaling or IBus composition on a private, virtual KWin desktop."""

import argparse
import contextlib
import json
import os
from pathlib import Path
import re
import select
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

DISPLAY = "nuski-lab"
FONT = Path(__file__).resolve().parents[2] / "fixtures/test_sans.ttf"
TOOLS = ("kwin_wayland", "kscreen-doctor", "gdbus", "dbus-daemon", "setpriv")


def environment(home):
    # Only the private compositor, bus and input method can reach the probe.
    return {
        "HOME": str(home),
        "PATH": os.defpath,
        "LANG": "C.UTF-8",
        "TMPDIR": str(home),
        "XDG_RUNTIME_DIR": str(home),
        "DBUS_SESSION_BUS_ADDRESS": f"unix:path={home}/bus",
        "DBUS_SYSTEM_BUS_ADDRESS": f"unix:path={home}/no-system-bus",
        "KWIN_RENDER_NODES": "/dev/udmabuf",
        "KWIN_DISABLE_VULKAN": "1",
        "LP_NUM_THREADS": "1",
    }


@contextlib.contextmanager
def process(command, env, log, **options):
    proc = subprocess.Popen(command, cwd=env["HOME"], env=env, start_new_session=True,
                            stdin=subprocess.DEVNULL, stderr=log, **options)
    try:
        yield proc
    finally:
        with contextlib.suppress(ProcessLookupError):
            os.killpg(proc.pid, signal.SIGTERM)
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait(timeout=4)
        if proc.stdout:
            proc.stdout.close()


def wait_socket(proc, path):
    until = time.monotonic() + 15
    while not path.is_socket():
        if proc.poll() is not None:
            raise RuntimeError(f"{proc.args[0]} exited with {proc.returncode}")
        if time.monotonic() > until:
            raise RuntimeError(f"No socket at {path}")
        time.sleep(0.05)


@contextlib.contextmanager
def compositor(home, log, ime):
    env = environment(home)
    # KWin scripting needs a session bus. Do not let it activate desktop
    # portals, file managers or other services from the host.
    config = home / "bus.conf"
    config.write_text(f"""<busconfig>
<type>session</type><listen>{env["DBUS_SESSION_BUS_ADDRESS"]}</listen><auth>EXTERNAL</auth>
<policy context="default">
  <allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/>
</policy>
</busconfig>""")
    bus = ["dbus-daemon", "--config-file=" + str(config), "--nofork"]
    # Prevent file capabilities from switching KWin to real-time priority.
    kwin = ["setpriv", "--no-new-privs", "kwin_wayland", "--virtual", "--socket", DISPLAY,
            "--no-lockscreen", "--no-global-shortcuts", "--no-kactivities",
            "--width", "1024", "--height", "768", "--output-count", "2"]
    with process(bus, env, log, stdout=log) as daemon:
        wait_socket(daemon, home / "bus")
        method = ibus(home, env, log, kwin) if ime else contextlib.nullcontext()
        with method, process(kwin, env, log, stdout=log) as wm:
            wait_socket(wm, home / DISPLAY)
            yield dict(env, WAYLAND_DISPLAY=DISPLAY)


def command(env, *cmd):
    result = subprocess.run(cmd, env=env, text=True, stdout=subprocess.PIPE, timeout=20, check=True)
    return result.stdout.strip()


def outputs(env, expected):
    data = json.loads(command(env, "kscreen-doctor", "-j"))
    active = sorted((o for o in data["outputs"] if o["enabled"]), key=lambda o: o["pos"]["x"])
    if [o["scale"] for o in active] != expected:
        raise RuntimeError(f"Unexpected display configuration {active}")
    print("Outputs", [(o["name"], o["scale"]) for o in active], flush=True)
    return [o["name"] for o in active]


def configure(env, target, scale):
    command(env, "kscreen-doctor", f"output.{target}.scale.{scale}")
    outputs(env, [1, scale])


def dbus(env, path, method, *args):
    return command(env, "gdbus", "call", "--session", "--dest", "org.kde.KWin",
                   "--object-path", path, "--method", method, *args)


def move(env, target, step):
    # Only KWin can position a Wayland toplevel. Move this mapped window,
    # preserving its wl_surface across changes to the preferred buffer scale.
    print("Moving probe to", target, flush=True)
    script = Path(env["HOME"]) / f"move-{step}.js"
    script.write_text(f"""
const output = workspace.screens.find(s => s.name === {json.dumps(target)});
const probe = workspace.windowList().find(w => w.caption === "Nuski Wayland probe");
workspace.sendClientToScreen(probe, output);
""")
    result = dbus(env, "/Scripting", "org.kde.kwin.Scripting.loadScript", str(script), script.stem)
    match = re.fullmatch(r"\((\d+),\)", result)
    if not match:
        raise RuntimeError(f"Loading KWin script failed {result}")
    dbus(env, "/Scripting/Script" + match[1], "org.kde.kwin.Script.run")


def receipt(proc, value):
    if not select.select([proc.stdout], [], [], 20)[0]:
        raise RuntimeError(f"No receipt for {value!r}")
    line = proc.stdout.readline().decode().strip()
    print(line, flush=True)
    return line


def expect(proc, value):
    line = receipt(proc, value)
    if line != value:
        raise RuntimeError(f"Expected {value!r}, received {line!r}")


def configured_size(protocol):
    # A zero size in xdg_toplevel.configure lets the client keep its choice.
    width, height = 321, 181
    configurations = re.findall(r"xdg_toplevel[#@]\d+\.configure\((\d+), (\d+),", protocol)
    if not configurations:
        raise RuntimeError("Missing Wayland configure in probe log")
    for w, h in configurations:
        width, height = int(w) or width, int(h) or height
    return width, height


def expect_frame(proc, trace, scale):
    line = receipt(proc, "frame")
    protocol = trace.read_text()
    width, height = configured_size(protocol)
    px, py = int(width * scale + 0.5), int(height * scale + 0.5)
    value = f"frame {scale} {width}x{height} {px}x{py}"
    if line != value:
        raise RuntimeError(f"Expected {value!r} per KWin configure, received {line!r}")
    sizes = re.findall(r"wl_surface[#@]\d+\.damage_buffer\(0, 0, (\d+), (\d+)\)", protocol)
    if not sizes or sizes[-1] != (str(px), str(py)):
        raise RuntimeError(f"Missing full buffer damage for {px}x{py}")


def verify_negotiation(trace):
    protocol = trace.read_text()
    for action in ("set_mode", "configure"):
        if not re.search(rf"zxdg_toplevel_decoration_v1[#@]\d+\.{action}\(2\)", protocol):
            raise RuntimeError(f"Missing XDG server-side decoration {action}(2)")


def exercise_scale(proc, env, left, right, trace):
    move(env, left, "start")
    configure(env, right, 1.5)
    move(env, right, "across")
    expect_frame(proc, trace, 1.5)
    configure(env, right, 1.25)
    expect_frame(proc, trace, 1.25)
    move(env, left, "return")
    expect_frame(proc, trace, 1)
    scales = re.findall(r"wp_fractional_scale_v1[#@]\d+\.preferred_scale\((\d+)\)", trace.read_text())
    if scales[-3:] != ["180", "150", "120"]:
        raise RuntimeError(f"Unexpected compositor scale sequence {scales}")


def find_ibus():
    for directory in ("/usr/lib/ibus", "/usr/libexec", "/usr/libexec/ibus", "/usr/lib64/ibus"):
        executable = Path(directory) / "ibus-wayland"
        if os.access(executable, os.X_OK):
            return executable
    return None


@contextlib.contextmanager
def ibus(home, env, log, kwin):
    env.update(IBUS_ADDRESS=f"unix:path={home}/ibus", IBUS_USE_PORTAL="0",
               GSETTINGS_BACKEND="memory", IBUS_ENABLE_CTRL_SHIFT_U="1",
               KWIN_IM_WAYLAND_DEBUG="1")
    daemon = ["ibus-daemon", "--single", "--emoji-extension=disable", "--cache=none",
              "--address=" + env["IBUS_ADDRESS"]]
    with process(daemon, env, log, stdout=log) as engine:
        wait_socket(engine, home / "ibus")
        command(env, "gdbus", "call", "--address", env["IBUS_ADDRESS"], "--dest", "org.freedesktop.IBus",
                "--object-path", "/org/freedesktop/IBus", "--method", "org.freedesktop.IBus.SetGlobalEngine",
                "xkb:us::eng")
        kwin.extend(["--inputmethod", find_ibus()])
        yield


def words(*values):
    return struct.pack(f"={len(values)}I", *values)


def string(value):
    data = value.encode() + b"\0"
    return words(len(data)) + data + bytes(-len(data) % 4)


def send(sock, obj, opcode, data):
    sock.sendall(words(obj, (len(data) + 8) << 16 | opcode) + data)


def bind_keyboard(sock):
    # KWin's fake-input testing interface v4. The only connection is to
    # the private compositor socket created by this invocation.
    interface = string("org_kde_kwin_fake_input")
    send(sock, 1, 1, words(2))  # wl_display.get_registry
    send(sock, 1, 0, words(3))  # wl_display.sync
    with sock.makefile("rb") as stream:
        while True:
            obj, tag = struct.unpack("=II", stream.read(8))
            data = stream.read((tag >> 16) - 8)
            if obj == 3:
                raise RuntimeError("KWin did not advertise its test keyboard")
            if obj == 2 and data[4:-4] == interface:
                break
    send(sock, 2, 0, data[:4] + interface + words(4, 4))
    send(sock, 4, 0, string("Nuski") + string("Private compositor IME check"))


def chord(sock, *keys):
    for code in keys:
        send(sock, 4, 10, words(code, 1))
    for code in reversed(keys):
        send(sock, 4, 10, words(code, 0))


def exercise_ime(proc, home, kwin_log, trace):
    # IBus receives the keyboard before its engine is ready. During this
    # interval it forwards Ctrl+Shift+U as ordinary keys. Wait for its
    # initial empty preedit before sending the first chord.
    deadline = time.monotonic() + 15
    while not re.search(r'zwp_input_method_context_v1[#@]\d+\.preedit_string\(\d+, "", ""\)',
                        kwin_log.read_text()):
        if time.monotonic() > deadline:
            raise RuntimeError("IBus did not initialize its input context")
        time.sleep(0.05)
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(5)
        sock.connect(str(home / DISPLAY))
        bind_keyboard(sock)
        chord(sock, 29, 42, 22)  # Ctrl+Shift+U
        expect(proc, "preedit u")
        for key in (6, 5, 11, 32, 28):  # 540d, Enter
            chord(sock, key)
        expect(proc, "committed New 名 1")
        expect(proc, "undo restored selection")
    if '.commit_string("名")' not in trace.read_text():
        raise RuntimeError("Missing text-input-v3 commit from KWin")


def run(args, home):
    prefix = "ime-" if args.ime else ""
    kwin_log = args.output / (prefix + "kwin.log")
    trace = args.output / (prefix + "probe.log")
    with kwin_log.open("w") as log, compositor(home, log, args.ime) as env, trace.open("w") as client_log:
        left, right = outputs(env, [1, 1])
        client = dict(env, WAYLAND_DEBUG="client")
        cmd = [args.binary.resolve(), FONT, "--ime" if args.ime else "--scale"]
        with process(cmd, client, client_log, stdout=subprocess.PIPE, bufsize=0) as proc:
            expect_frame(proc, trace, 1)
            expect(proc, "mapped wayland system")
            verify_negotiation(trace)
            if args.ime:
                exercise_ime(proc, home, kwin_log, trace)
            else:
                exercise_scale(proc, env, left, right, trace)
            if proc.wait(timeout=10):
                raise RuntimeError(f"Probe exited with {proc.returncode}")


def run_private(args):
    # Use a short runtime path even when the build tree exceeds AF_UNIX's
    # path length. The directory descriptor stays open until all children exit.
    # Unix socket paths must also fit when the source or build tree is deeply nested.
    with tempfile.TemporaryDirectory(prefix="nuski-kw-", dir="/tmp") as temp:
        descriptor = os.open(temp, os.O_DIRECTORY)
        try:
            run(args, Path(f"/proc/{os.getpid()}/fd/{descriptor}"))
        finally:
            os.close(descriptor)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--output", type=Path, default=Path("wayland-lab"))
    parser.add_argument("--ime", action="store_true", help="Run the IBus composition scenario")
    args = parser.parse_args()
    tools = TOOLS + (("ibus-daemon",) if args.ime else ())
    missing = [tool for tool in tools if not shutil.which(tool, path=os.defpath)]
    if not os.access("/dev/udmabuf", os.R_OK | os.W_OK):
        missing.append("/dev/udmabuf")
    if args.ime and not find_ibus():
        missing.append("ibus-wayland")
    if missing:
        print("Missing KWin test dependencies", *missing)
        return 77
    args.output.mkdir(parents=True, exist_ok=True)
    run_private(args)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, OSError, subprocess.SubprocessError, ValueError, struct.error) as error:
        print(f"Wayland lab failed. {error}", file=sys.stderr)
        sys.exit(1)
