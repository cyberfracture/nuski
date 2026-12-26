# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Exercise a Nuski XCB client against Kate and Dolphin on a private desktop."""

import contextlib
import os
from pathlib import Path
import secrets
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time


COPY_TEXT = "Nuski → Kate  Σ % # 🚀"


def until(condition, description, seconds=15):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        result = condition()
        if result:
            return result
        time.sleep(0.05)
    raise TimeoutError("Timed out waiting for " + description)


def stop(process):
    if process.returncode is not None:
        return
    # Include workers spawned by D-Bus and the desktop clients in teardown.
    with contextlib.suppress(ProcessLookupError):
        os.killpg(process.pid, signal.SIGTERM)
    try:
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        process.wait()


class Desktop:
    def __init__(self, home, cleanup):
        self.home = home
        self.cleanup = cleanup
        self.log = cleanup.enter_context((home / "desktop.log").open("w"))
        self.events = home / "events"
        self.events.touch()
        # KDE appends long worker socket names. Keep the runtime path short
        # even when TMPDIR points deep into a build tree.
        fd = os.open(home, os.O_DIRECTORY)
        cleanup.callback(os.close, fd)
        runtime = f"/proc/{os.getpid()}/fd/{fd}/run"
        (home / "run").mkdir(mode=0o700)
        (home / "Xauthority").touch(mode=0o600)
        # No inherited display, session bus, desktop configuration or Qt plugins.
        self.env = dict(PATH=os.environ["PATH"], LC_ALL="C.UTF-8", HOME=str(home),
                        XDG_RUNTIME_DIR=runtime, TMPDIR=runtime, GIT_CEILING_DIRECTORIES=str(home),
                        DBUS_SYSTEM_BUS_ADDRESS=f"unix:path={runtime}/absent",
                        XAUTHORITY=str(home / "Xauthority"), XDG_SESSION_TYPE="x11",
                        QT_QPA_PLATFORM="xcb", QT_SCALE_FACTOR="1", QT_STYLE_OVERRIDE="Fusion",
                        NUSKI_INTEROP_X11="1")

    def run(self, *args, check=True, input_text=None):
        return subprocess.run(args, cwd=self.home, env=self.env, text=True, check=check,
                              stdout=subprocess.PIPE, stderr=self.log, input=input_text,
                              timeout=10).stdout.strip()

    def launch(self, *args, output=subprocess.DEVNULL):
        process = subprocess.Popen(args, cwd=self.home, env=self.env, stdout=output,
                                   stderr=self.log, start_new_session=True, text=True)
        self.cleanup.callback(stop, process)
        return process

    def ready_line(self, *args):
        process = self.launch(*args, output=subprocess.PIPE)
        if select.select([process.stdout], [], [], 15)[0]:
            result = process.stdout.readline().strip()
            if result and process.poll() is None:
                return result
        raise RuntimeError(f"{args[0]} did not start")

    def start(self):
        # Xvfb loads the cookie from -auth before choosing an unused display.
        cookie = secrets.token_hex(16)
        self.run("xauth", "source", "-", input_text=f"add :0 . {cookie}\n")
        number = self.ready_line("Xvfb", "-displayfd", "1", "-nolisten", "tcp",
                                 "-screen", "0", "1600x900x24", "-dpi", "96",
                                 "-auth", self.env["XAUTHORITY"])
        display = f":{int(number)}"
        self.run("xauth", "source", "-", input_text=f"add {display} . {cookie}\n")
        self.env["DISPLAY"] = display
        self.start_bus()
        self.launch("openbox", "--sm-disable", "--startup", "touch manager-ready")
        until((self.home / "manager-ready").exists, "Openbox startup")

    def start_bus(self):
        # No service directories. KDE must never activate external desktop
        # services such as a portal or a notification daemon during this test.
        (self.home / "session.conf").write_text(f"""
            <busconfig>
              <type>session</type>
              <listen>unix:path={self.env["XDG_RUNTIME_DIR"]}/bus</listen>
              <auth>EXTERNAL</auth>
              <policy context="default">
                <allow own="*"/>
                <allow send_destination="*"/>
                <allow receive_sender="*"/>
              </policy>
            </busconfig>
        """)
        self.env["DBUS_SESSION_BUS_ADDRESS"] = self.ready_line(
            "dbus-daemon", "--config-file=session.conf", "--nofork", "--print-address=1")

    def xdo(self, *args):
        return self.run("xdotool", *map(str, args))

    def window(self, process, title):
        def lookup():
            if process.poll() is not None:
                raise RuntimeError(f"{title} exited with {process.returncode}")
            windows = self.run("xdotool", "search", "--onlyvisible", "--all",
                               "--pid", str(process.pid), "--name", title, check=False)
            return windows.splitlines()[-1] if windows else None

        return until(lookup, title, 30)

    def expect(self, event, count=1):
        def observed():
            lines = self.events.read_text().splitlines()
            return lines.count(event) >= count and lines
        return until(observed, event)


def titlebar(d, client):
    def extents():
        line = d.run("xprop", "-id", client, "_NET_FRAME_EXTENTS")
        return "(CARDINAL)" in line and list(map(int, line.partition("=")[2].split(",")))

    left, right, top, bottom = until(extents, "Openbox frame")
    if top <= max(left, right, bottom):
        raise AssertionError("Missing system titlebar")
    d.xdo("windowactivate", "--sync", client, "windowmove", client, 1060, 160)
    for event in ("maximized", "restored"):
        geometry = dict(line.split("=") for line in d.xdo("getwindowgeometry", "--shell", client).splitlines())
        x, y = int(geometry["X"]) + 180, int(geometry["Y"]) - top // 2
        d.xdo("mousemove", x, y, "click", "--repeat", "2", "--delay", "90", "1")
        d.expect(event)
    print(f"XCB Openbox titlebar {top}px, maximize and restore passed", flush=True)


def clipboard(d, client):
    incoming = "Kate → Nuski  café 日本語"
    document = d.home / "sample.txt"
    document.write_text(incoming)
    kate = d.window(d.launch("kate", "--startanon", str(document)), "sample.txt")

    def copied():
        d.xdo("windowactivate", "--sync", kate, "key", "ctrl+a", "ctrl+c")
        return d.run("xclip", "-selection", "clipboard", "-o", check=False) == incoming

    until(copied, "Kate to own CLIPBOARD")
    d.xdo("windowactivate", "--sync", client, "key", "ctrl+v")
    d.expect("paste " + incoming)
    d.xdo("key", "ctrl+c")
    d.expect("copy")
    d.xdo("windowactivate", "--sync", kate, "key", "ctrl+a", "ctrl+v", "ctrl+s")
    until(lambda: document.read_text().removesuffix("\n") == COPY_TEXT, "saved Kate paste")
    d.xdo("key", "alt+F4")
    print("Kate ↔ Nuski UTF-8 clipboard passed", flush=True)


def drag_from_dolphin(d, manager, client, accept):
    # A fresh Dolphin profile uses icon view and a Places sidebar. Start on
    # the first selected item and cross Qt's drag threshold inside the view.
    d.xdo("windowactivate", "--sync", manager, "key", "ctrl+a",
          "mousemove", "--window", manager, 220, 85, "mousedown", 1,
          "sleep", 0.15, "mousemove", "--window", manager, 250, 85, "sleep", 0.2,
          "keydown", "ctrl", "mousemove", "--window", client, 100 if accept else 315, 160)
    d.expect("accept" if accept else "reject")
    d.xdo("mouseup", 1, "keyup", "ctrl")
    return d.expect("delivered" if accept else "leave")


def start_drag(d, client, manager, number, copy=False):
    d.xdo("windowactivate", "--sync", client, "mousemove", "--window", client, 150, 150,
          "mousedown", 1)
    d.expect("started", number)
    if copy:
        # Explicit copy modifier avoids Dolphin's interactive action picker.
        d.xdo("keydown", "ctrl")
    d.xdo("mousemove", "--window", manager, 580, 320, "sleep", 0.25)


def exercise(d, binary):
    d.start()
    folder = d.home / "incoming"
    folder.mkdir()
    incoming = [folder / "A+B #.txt", folder / "日本 %.txt"]
    outgoing = [d.home / "café %2F.txt", d.home / "日本 #2.txt"]
    for path in incoming + outgoing:
        path.write_text("file contents " + path.name)
    with d.events.open("w") as output:
        probe = d.launch(binary, COPY_TEXT, *outgoing, output=output)
    client = d.window(probe, "Nuski Interop")
    d.expect("XCB system")
    titlebar(d, client)
    clipboard(d, client)
    dolphin = d.launch("dolphin", "--new-window", str(folder))
    manager = d.window(dolphin, "incoming")
    d.xdo("windowmove", manager, 80, 100, "windowsize", manager, 880, 620)
    d.xdo("windowmove", client, 1060, 160)
    verify_drops(d, client, manager, incoming)
    verify_source(d, client, manager, folder, outgoing)
    close_during_drag(d, client, manager, probe)
    # Also inspect the completed log so delayed duplicate deliveries fail.
    verify_received(d.events.read_text().splitlines(), incoming)


def verify_received(lines, incoming):
    paths = [Path(line[5:]) for line in lines if line.startswith("file ")]
    if sorted(paths) != sorted(incoming) or lines.count("drop copy") != 1 or lines.count("enter") != 2:
        raise AssertionError("Wrong file paths or action from Dolphin")
    if lines.count("delivered") != 1 or "unexpected drop" in lines:
        raise AssertionError("Expected exactly one accepted delivery")


def verify_drops(d, client, manager, incoming):
    def listing_ready():
        # The window appears before Dolphin has finished its first listing.
        d.xdo("windowactivate", "--sync", manager, "key", "ctrl+a", "ctrl+c")
        uris = d.run("xclip", "-selection", "clipboard", "-o", "-target", "text/uri-list", check=False)
        return len(uris.splitlines()) == len(incoming)

    until(listing_ready, "Dolphin directory listing")
    lines = drag_from_dolphin(d, manager, client, False)
    if lines.count("enter") != 1 or {"drop copy", "unexpected drop", "delivered"}.intersection(lines):
        raise AssertionError("Rejected drag delivered files")
    lines = drag_from_dolphin(d, manager, client, True)
    verify_received(lines, incoming)
    print("Dolphin → Nuski rejection and two-file copy passed", flush=True)


def verify_source(d, client, manager, folder, outgoing):
    start_drag(d, client, manager, 1)
    d.xdo("key", "Escape")
    d.expect("cancelled")
    d.xdo("mouseup", 1)
    if any((folder / path.name).exists() for path in outgoing):
        raise AssertionError("Escape copied files")
    start_drag(d, client, manager, 2, copy=True)
    d.xdo("mouseup", 1)
    d.expect("finished")
    d.xdo("keyup", "ctrl")
    for path in outgoing:
        target = folder / path.name
        until(lambda: target.exists() and target.read_bytes() == path.read_bytes(), "copy of " + path.name)
    print("Nuski → Dolphin Escape and two-file copy passed", flush=True)


def close_during_drag(d, client, manager, probe):
    start_drag(d, client, manager, 3)
    d.xdo("key", "alt+F4")
    if probe.wait(timeout=10):
        raise AssertionError("Native client exited with an error")
    d.xdo("mouseup", 1)
    stages = {"started", "cancelled", "performed", "finished"}
    actual = [event for event in d.events.read_text().splitlines() if event in stages]
    if actual != ["started", "cancelled", "started", "performed", "finished", "started", "cancelled"]:
        raise AssertionError(f"Unexpected outbound lifecycle {actual}")
    print("Managed source closure during a drag passed", flush=True)


def main(binary):
    required = ("Xvfb", "xauth", "dbus-daemon", "openbox", "xprop", "xdotool", "xclip", "kate", "dolphin")
    missing = [name for name in required if not shutil.which(name)]
    if missing:
        print("Missing " + ", ".join(missing))
        return 77
    with tempfile.TemporaryDirectory() as home, contextlib.ExitStack() as cleanup:
        d = Desktop(Path(home), cleanup)
        try:
            exercise(d, Path(binary).resolve())
        except Exception:
            print("Nuski events", d.events.read_text(), file=sys.stderr)
            print((d.home / "desktop.log").read_text()[-2400:], file=sys.stderr)
            raise
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
