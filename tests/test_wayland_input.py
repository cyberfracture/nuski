# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Drive the native client over a private socket, without a desktop or compositor."""

import collections
import ctypes
import os
import socket
import struct
import subprocess
import sys

XDG = "zxdg_decoration_manager_v1"
KDE = "org_kde_kwin_server_decoration_manager"
ICONS = "xdg_toplevel_icon_manager_v1"
IDLE_INHIBIT = "zwp_idle_inhibit_manager_v1"

# Each of these requests creates a new object in its first argument.
CREATES = {
    ("wl_display", 1): "wl_registry",
    ("wl_shm", 0): "wl_shm_pool",
    ("wl_shm_pool", 0): "wl_buffer",
    (ICONS, 1): "xdg_toplevel_icon_v1",
    (IDLE_INHIBIT, 1): "idle_inhibitor",
    ("wl_compositor", 0): "wl_surface",
    ("xdg_wm_base", 2): "xdg_surface",
    ("xdg_surface", 1): "xdg_toplevel",
    ("wl_seat", 0): "wl_pointer",
    ("wl_seat", 1): "wl_keyboard",
    ("wp_cursor_shape_manager_v1", 1): "cursor",
    ("zwp_text_input_manager_v3", 1): "text",
    ("wl_data_device_manager", 1): "clipboard",
    (XDG, 1): "xdg_frame",
    (KDE, 0): "kde_frame",
}
MANAGERS = {"wp_cursor_shape_manager_v1": 1, "zwp_text_input_manager_v3": 1,
            "wl_data_device_manager": 3}


def words(*values):
    return struct.pack(f"={len(values)}I", *values)


def string(value):
    data = value.encode() + b"\0"
    return words(len(data)) + data + bytes(-len(data) % 4)


class Display:
    def __init__(self, sock, stream, services=()):
        self.sock = sock
        self.stream = stream
        self.services = services
        self.types = {1: "wl_display"}
        self.ids = {"wl_display": 1}
        self.globals = {}
        self.counts = collections.Counter()
        self.text_state = {}
        self.shell_version = 1

    def send(self, interface, opcode, payload=b""):
        header = words(self.ids[interface], (len(payload) + 8) << 16 | opcode)
        self.sock.sendall(header + payload)

    def announce(self, interface, version):
        name = len(self.globals) + 1
        self.globals[name] = interface
        self.send("wl_registry", 0, words(name) + string(interface) + words(version))
        return name

    def register(self, interface, obj):
        self.types[obj] = interface
        self.ids[interface] = obj
        if interface == "wl_registry":
            self.announce("wl_compositor", 4)
            self.announce("wl_shm", 1)
            self.announce("xdg_wm_base", self.shell_version)
            for service in self.services:
                self.announce(service, 1)
        elif interface == "wl_seat":
            self.send("wl_seat", 0, words(3))  # pointer and keyboard

    def request(self):
        obj, tag = struct.unpack("=II", self.stream.read(8))
        data = self.stream.read((tag >> 16) - 8)
        key = self.types[obj], tag & 0xffff
        self.counts[key] += 1
        if key[0] == "text":
            self.text_state[key[1]] = data
        if key in CREATES:
            self.register(CREATES[key], struct.unpack_from("=I", data)[0])
        elif key == ("wl_display", 0):
            self.register("callback", struct.unpack("=I", data)[0])
            self.send("callback", 0, words(1))
            self.send("wl_display", 1, data)  # delete_id
        elif key == ("wl_registry", 0):
            name = struct.unpack_from("=I", data)[0]
            self.register(self.globals[name], struct.unpack_from("=I", data, -4)[0])
        return key, data

    def until(self, interface, opcode):
        while True:
            key, data = self.request()
            if key == (interface, opcode):
                return data

    def sync(self):
        # All requests caused by earlier events must precede the pong.
        self.send("xdg_wm_base", 0, words(42))
        self.until("xdg_wm_base", 3)

    def focus(self):
        surface = self.ids["wl_surface"]
        self.send("wl_keyboard", 1, words(1, surface, 0))
        self.send("wl_pointer", 0, words(2, surface, 512, 512))
        self.sync()

    def check_devices(self, seats, managers):
        for request, created in CREATES.items():
            if created in ("wl_pointer", "wl_keyboard", "cursor", "text", "clipboard"):
                expected = seats if request[0] == "wl_seat" else managers
                if self.counts[request] != expected:
                    raise AssertionError(f"{created}: expected {expected} bindings, got {self.counts[request]}")


def check_icons(display):
    display.send(ICONS, 0, words(32))
    display.send(ICONS, 1)
    for side in (1, 2):
        buf = display.until("wl_shm_pool", 0)
        if buf != words(display.ids["wl_buffer"], 0, side, side, side * 4, 0):
            raise AssertionError("Invalid icon buffer")
        if display.until("xdg_toplevel_icon_v1", 2) != words(display.ids["wl_buffer"], 1):
            raise AssertionError("Wrong icon attachment")
    top = display.ids["xdg_toplevel"]
    if display.until(ICONS, 2) != words(top, display.ids["xdg_toplevel_icon_v1"]):
        raise AssertionError("Missing toplevel icon")
    display.until("xdg_toplevel_icon_v1", 0)
    if display.counts["wl_buffer", 0]:
        raise AssertionError("Icon buffer destroyed before its owner")
    if display.until(ICONS, 2) != words(top, 0) or display.counts["wl_buffer", 0] != 2:
        raise AssertionError("Missing reset or unreleased icon buffers")


def exercise(display):
    display.until("wl_surface", 6)  # initial commit
    display.send("xdg_toplevel", 0, words(0, 0, 0))
    display.send("xdg_surface", 0, words(1))
    if ICONS in display.services:
        check_icons(display)
    # The seat appears after startup. Its managers arrive in a different order.
    managers = [display.announce(name, version) for name, version in MANAGERS.items()]
    seat = display.announce("wl_seat", 5)
    display.sync()
    display.sync()  # receive requests from the seat capabilities event
    display.check_devices(1, 1)
    display.focus()

    for name in managers:
        display.send("wl_registry", 1, words(name))
    for name, version in MANAGERS.items():
        display.announce(name, version)
    display.sync()
    display.check_devices(1, 2)
    if display.counts["cursor", 1] != 2:
        raise AssertionError("cursor shape was not restored on the replacement manager")

    # A second seat is already advertised when the active one disappears.
    display.announce("wl_seat", 5)
    display.send("wl_registry", 1, words(seat))
    display.sync()
    display.sync()
    display.check_devices(2, 3)
    display.focus()
    # Deliver the final press and native close in one socket write.
    display.sock.sendall(words(display.ids["wl_keyboard"], (24 << 16) | 3, 20, 100, 30, 1,
                               display.ids["xdg_toplevel"], (8 << 16) | 1))


def run_client(binary, option, scenario, services=(), *, x11=""):
    server, client = socket.socketpair()
    with server, client, server.makefile("rb") as stream:
        server.settimeout(5)
        env = dict(os.environ, WAYLAND_SOCKET=str(client.fileno()), WAYLAND_DISPLAY="nuski-virt-input",
                   DISPLAY=x11, DBUS_SESSION_BUS_ADDRESS="")
        with subprocess.Popen([binary, option], env=env, pass_fds=(client.fileno(),)) as proc:
            client.close()
            try:
                scenario(Display(server, stream, services))
                return proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.terminate()


def expect_mode(display, focused, expected):
    surface = display.ids["wl_surface"]
    if focused:
        display.send("wl_keyboard", 1, words(10, surface, 0))
    else:
        display.send("wl_keyboard", 2, words(11, surface))
    title = display.until("xdg_toplevel", 2)
    if title != string(expected):
        raise AssertionError(f"{display.services} expected {expected}, got {title!r}")


def check_frame(display, requested, granted, expected):
    protocol = "xdg_frame" if XDG in display.services else "kde_frame"
    if display.services and display.until(protocol, 1) != words(requested):
        raise AssertionError(f"Wrong decoration request for {display.services}")
    display.until("wl_surface", 6)
    if display.services:
        display.send(protocol, 0, words(granted))
    display.send("xdg_toplevel", 0, words(0, 0, 0))
    display.send("xdg_surface", 0, words(1))
    if display.until("xdg_toplevel", 2) != string("ready"):
        raise AssertionError("Frame client did not install its focus handler")
    display.announce("wl_seat", 5)
    display.sync()
    display.sync()
    expect_mode(display, True, expected)
    if XDG in display.services and expected == "system":
        display.send(protocol, 0, words(1))
        expect_mode(display, False, "system")  # Pending until the next configure.
        display.send("xdg_surface", 0, words(2))
        expect_mode(display, True, "client")
    display.send("xdg_toplevel", 1)


def frames(binary):
    # Protocol modes are none (0, KDE only), client (1) and server (2).
    cases = [
        ((), True, 0, 0, "client"),
        ((), False, 0, 0, "none"),
        ((XDG,), True, 2, 2, "system"),
        ((XDG,), True, 2, 1, "client"),
        ((XDG,), False, 1, 1, "none"),
        ((KDE,), True, 2, 2, "system"),
        ((KDE,), False, 0, 0, "none"),
        ((KDE, XDG), True, 2, 2, "system"),
    ]
    for services, decorated, request, grant, expected in cases:
        option = "--wayland-frame" if decorated else "--wayland-bare"
        print(option, services, "grant", grant, "expect", expected, flush=True)
        rc = run_client(binary, option, lambda d: check_frame(d, request, grant, expected), services)
        if rc:
            return rc
    return 0


def enter_editor(display):
    display.until("wl_surface", 6)
    display.send("xdg_toplevel", 0, words(320, 100, 0))
    display.send("xdg_surface", 0, words(1))
    if display.until("xdg_toplevel", 2) != string("ready"):
        raise AssertionError("No editor")
    display.announce("zwp_text_input_manager_v3", 1)
    display.announce("wl_seat", 5)
    display.sync()
    display.sync()
    display.focus()
    display.send("text", 0, words(display.ids["wl_surface"]))  # enter
    display.until("text", 7)


def privacy(display):
    enter_editor(display)
    if display.text_state.get(3) != string("public") + words(6, 6):
        raise AssertionError("Expected initial public context")

    def send_commit(value, offset=0):
        display.send("text", 3, string(value))
        display.send("text", 5, words(display.counts["text", 7] + offset))

    def switch(value, expected):
        send_commit(value)
        display.until("text", 2)  # disable the old editor
        display.until("text", 7)
        if expected:
            display.until("text", 1)
            if display.until("text", 5) != expected:
                raise AssertionError("Missing native privacy hints")
            display.until("text", 7)
        display.sync()
        if display.counts["text", 3] != 1:
            raise AssertionError("Published protected surrounding text or selection")

    switch("A", words(0x80, 0))  # inherited sensitivity
    send_commit("stale", -2)
    display.send("text", 4, words(1, 0))
    send_commit("invalid")
    switch("B", words(0xc0, 8))  # password purpose and hidden text
    display.send("text", 2, string("preview") + words(7, 7))
    display.send("text", 5, words(display.counts["text", 7]))
    switch("C", None)  # read-only
    send_commit("ignored")
    display.sync()
    if display.counts["text", 1] != 3 or display.counts["text", 3] != 1:
        raise AssertionError("Read-only editor enabled the input method")
    display.send("xdg_toplevel", 1)


def composition(display):
    enter_editor(display)
    if display.text_state.get(3) != string("New name") + words(4, 8):
        raise AssertionError("Expected a reversed byte selection in the initial context")

    def batch(expected, *messages, offset=0):
        display.sync()
        for opcode, payload in messages:
            display.send("text", opcode, payload)
        display.send("text", 5, words(display.counts["text", 7] + offset))
        receipt = display.until("xdg_toplevel", 2)
        if receipt != string(expected):
            raise AssertionError(f"Expected {expected}, received {receipt!r}")
        print("Wayland IME", expected, flush=True)

    batch("New name|n|0", (2, string("n") + words(1, 1)))
    batch("New name||0")  # pending preedit resets to empty at each done
    batch("New name|na|0", (2, string("na") + words(0, 2)))
    display.sync()
    serial = display.counts["text", 7]
    batch("New 名||1", (3, string("名")), offset=-1)
    display.sync()
    if serial != display.counts["text", 7]:
        raise AssertionError("Client committed state for a mismatched done serial")
    batch("New 名!||2", (3, string("!")))
    display.sync()
    if display.text_state[3] != string("New 名!") + words(8, 8):
        raise AssertionError("Missing post-commit UTF-8 context")
    batch("New 山|p|3", (2, string("p") + words(0xffffffff, 0xffffffff)),
          (3, string("山")), (4, words(4, 0)))
    batch("New ||4", (4, words(3, 0)))
    display.send("xdg_toplevel", 1)


def window_state(display):
    display.shell_version = 6
    display.until("wl_surface", 6)
    display.send("xdg_toplevel", 0, words(0, 0, 0))
    display.send("xdg_surface", 0, words(1))
    if display.until("xdg_toplevel", 8) != words(500, 300):
        raise AssertionError("Missing updated minimum")
    display.until("xdg_toplevel", 9)
    if display.until("xdg_toplevel", 2) != string("ready"):
        raise AssertionError("No state probe")
    display.announce("wl_seat", 5)
    display.sync()
    display.sync()
    serial = 1

    def configure(width, height, states, before, after):
        nonlocal serial
        serial += 1
        display.send("xdg_toplevel", 0, words(width, height, 4 * len(states), *states))
        expect_mode(display, True, before)
        display.send("xdg_surface", 0, words(serial))
        if display.until("xdg_surface", 4) != words(serial):
            raise AssertionError("Wrong configure serial")
        expect_mode(display, False, after)

    normal = "500x300/500x300/plain/visible/"
    maximized = "1100x800/500x300/max/visible/"
    configure(1100, 800, [1], normal, maximized + "SR")
    configure(0, 0, [], maximized, normal + "SR")
    configure(1100, 800, [1], normal, maximized + "SR")
    fullscreen = "1200x900/500x300/max/visible/"
    configure(1200, 900, [2], maximized, fullscreen + "SR")
    configure(0, 0, [], fullscreen, normal + "SR")
    previous = normal
    for edge in range(5, 9):
        tiled = f"{600 + edge}x700/500x300/plain/visible/"
        configure(600 + edge, 700, [edge], previous, tiled + "R")
        previous = tiled
    configure(800, 0, [], previous, "800x300/800x300/plain/visible/R")
    visible = "800x300/800x300/plain/visible/"
    suspended = "800x300/800x300/plain/suspended/"
    configure(0, 0, [9], visible, suspended)
    configure(0, 360, [], suspended, "800x360/800x360/plain/visible/R")
    display.send("xdg_toplevel", 1)


def check_ergonomics(display):
    display.until("wl_surface", 6)
    display.send("xdg_toplevel", 0, words(0, 0, 0))
    display.send("xdg_surface", 0, words(1))
    display.announce("wl_seat", 5)
    display.sync()
    display.sync()
    display.focus()
    display.send("wl_pointer", 3, words(21, 100, 0x113, 1))
    display.send("wl_pointer", 3, words(22, 101, 0x114, 1))
    if display.until("wl_pointer", 0) != words(2, 0, 0, 0):
        raise AssertionError("CursorShape::Hidden did not clear wl_pointer surface")
    if display.counts[IDLE_INHIBIT, 1] != 2 or display.counts["idle_inhibitor", 0] != 1:
        raise AssertionError(f"Unexpected idle inhibitor lifecycle counts: {display.counts}")
    idle_name = next(name for name, iface in display.globals.items() if iface == IDLE_INHIBIT)
    display.send("wl_registry", 1, words(idle_name))
    display.until("idle_inhibitor", 0)
    display.send("xdg_toplevel", 1)


def main(binary, mode="--input"):
    try:
        ctypes.CDLL("libwayland-client.so.0")
    except OSError:
        return 77
    if mode == "--frames":
        return frames(binary)
    if mode == "--ime":
        return run_client(binary, "--wayland-ime", composition)
    if mode == "--privacy":
        return run_client(binary, "--wayland-private", privacy)
    return (run_client(binary, "--wayland-input", exercise)
            or run_client(binary, "--wayland-input", exercise, (ICONS,))
            or run_client(binary, "--wayland-ergonomics", check_ergonomics, (IDLE_INHIBIT,))
            or run_client(binary, "--wayland-state", window_state))


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
