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

# Each of these requests creates a new object in its first argument.
CREATES = {
    ("wl_display", 1): "wl_registry",
    ("wl_compositor", 0): "wl_surface",
    ("xdg_wm_base", 2): "xdg_surface",
    ("xdg_surface", 1): "xdg_toplevel",
    ("wl_seat", 0): "wl_pointer",
    ("wl_seat", 1): "wl_keyboard",
    ("wp_cursor_shape_manager_v1", 1): "cursor",
    ("zwp_text_input_manager_v3", 1): "text",
    ("wl_data_device_manager", 1): "clipboard",
}
MANAGERS = {"wp_cursor_shape_manager_v1": 1, "zwp_text_input_manager_v3": 1,
            "wl_data_device_manager": 3}


def words(*values):
    return struct.pack(f"={len(values)}I", *values)


def string(value):
    data = value.encode() + b"\0"
    return words(len(data)) + data + bytes(-len(data) % 4)


class Display:
    def __init__(self, sock, stream):
        self.sock = sock
        self.stream = stream
        self.types = {1: "wl_display"}
        self.ids = {"wl_display": 1}
        self.globals = {}
        self.counts = collections.Counter()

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
            self.announce("xdg_wm_base", 1)
        elif interface == "wl_seat":
            self.send("wl_seat", 0, words(3))  # pointer and keyboard

    def request(self):
        obj, tag = struct.unpack("=II", self.stream.read(8))
        data = self.stream.read((tag >> 16) - 8)
        key = self.types[obj], tag & 0xffff
        self.counts[key] += 1
        if key in CREATES:
            self.register(CREATES[key], struct.unpack_from("=I", data)[0])
        elif key == ("wl_display", 0):
            self.register("callback", struct.unpack("=I", data)[0])
            self.send("callback", 0, words(1))
            self.send("wl_display", 1, data)  # delete_id
        elif key == ("wl_registry", 0):
            name = struct.unpack_from("=I", data)[0]
            self.register(self.globals[name], struct.unpack_from("=I", data, -4)[0])
        return key

    def until(self, interface, opcode):
        while self.request() != (interface, opcode):
            pass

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


def exercise(display):
    display.until("wl_surface", 6)  # initial commit
    display.send("xdg_toplevel", 0, words(0, 0, 0))
    display.send("xdg_surface", 0, words(1))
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
    display.send("xdg_toplevel", 1)  # close


def main(binary):
    try:
        ctypes.CDLL("libwayland-client.so.0")
    except OSError:
        return 77
    server, client = socket.socketpair()
    with server, client, server.makefile("rb") as stream:
        server.settimeout(5)
        env = dict(os.environ, WAYLAND_SOCKET=str(client.fileno()), WAYLAND_DISPLAY="nuski-virt-input",
                   DISPLAY="", DBUS_SESSION_BUS_ADDRESS="")
        with subprocess.Popen([binary, "--wayland-input"], env=env, pass_fds=(client.fileno(),)) as proc:
            client.close()
            try:
                exercise(Display(server, stream))
                return proc.wait(timeout=5)
            finally:
                if proc.poll() is None:
                    proc.terminate()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
