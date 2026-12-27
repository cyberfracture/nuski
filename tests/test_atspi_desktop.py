#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Drive two native Nuski windows through a private Linux AT-SPI registry."""

import ast
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile
import time

REGISTRY = ("org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root")
ACCESSIBLE = "org.a11y.atspi.Accessible"
ACTION = "org.a11y.atspi.Action"
TEXT = "org.a11y.atspi.Text"


def call(node, method, *args):
    bus, path = node
    result = subprocess.check_output([
        "gdbus", "call", "--session", "--dest", bus, "--object-path", path,
        "--method", method, *args,
    ], timeout=5, text=True)
    return result.strip()


def children(node):
    # A GVariant a(so) is a list of string pairs with optional type annotations.
    result = call(node, ACCESSIBLE + ".GetChildren")
    refs, = ast.literal_eval(result.replace("@a(so) ", "").replace("objectpath ", ""))
    return refs


def wait_for_roots(client, count):
    deadline = time.monotonic() + 10
    while True:
        roots = children(REGISTRY)
        if len(roots) == count:
            return roots
        if (count and client.poll() is not None) or time.monotonic() >= deadline:
            raise RuntimeError(f"Expected {count} AT-SPI roots, found {roots}, exit {client.poll()}")
        time.sleep(0.05)


def expect(actual, expected, step):
    if actual != expected:
        raise AssertionError(f"{step} expected {expected!r}, got {actual!r}")


def window_name(root):
    result = call(root, "org.freedesktop.DBus.Properties.Get", ACCESSIBLE, "Name")
    if not result.startswith("(<") or not result.endswith(">,)"):
        raise ValueError(f"Unexpected window name variant {result}")
    return ast.literal_eval(result[2:-3])


def check_properties(node, interface, **properties):
    # GetAll returns a GVariant dictionary containing a variant for each property.
    result = call(node, "org.freedesktop.DBus.Properties.GetAll", interface)
    for key, value in properties.items():
        if f"{key!r}: <{value!r}>" not in result:
            raise AssertionError(f"Expected {interface}.{key} = {value!r}, got {result}")


def inspect_window(root, title):
    submit, field, close = children(root)
    check_properties(submit, ACCESSIBLE, Name="Submit", AccessibleId="form/submit")
    check_properties(close, ACCESSIBLE, Name="Close", AccessibleId="form/close")
    role = "entry" if title == "First" else "password text"
    expect(call(field, ACCESSIBLE + ".GetRoleName"), f"('{role}',)", title)
    check_properties(field, ACCESSIBLE, Name="", Description="", AccessibleId="")
    check_properties(field, TEXT, CharacterCount=0, CaretOffset=0)
    expect(call(field, TEXT + ".GetNSelections"), "(0,)", "private selection")
    expect(call(field, TEXT + ".GetText", "0", "256"), "('',)", "private text")
    return {"submit": submit, "close": close}


def click(client, button, event):
    expect(call(button, ACTION + ".DoAction", "0"), "(true,)", f"press {button}")
    # DoAction acknowledges queued work. Wait for the owning window's callback.
    if not select.select([client.stdout], [], [], 5)[0]:
        raise TimeoutError(f"Waiting for {event}")
    expect(client.stdout.readline().strip(), event, "window callback")


def exercise(binary, closing, survivor):
    # The client needs only the private accessibility bus. Avoid launching desktop portals.
    env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS="")
    with subprocess.Popen([binary], stdout=subprocess.PIPE, text=True, env=env) as client:
        try:
            roots = {window_name(r): r for r in wait_for_roots(client, 2)}
            expect(set(roots), {"First", "Second"}, "registered windows")
            controls = {title: inspect_window(root, title) for title, root in roots.items()}
            click(client, controls["First"]["submit"], "First 1")
            click(client, controls["Second"]["submit"], "Second 1")
            click(client, controls[closing]["close"], f"closed {closing}")
            expect(wait_for_roots(client, 1), [roots[survivor]], "surviving root")
            click(client, controls[survivor]["submit"], f"{survivor} 2")
            click(client, controls[survivor]["close"], f"closed {survivor}")
            output, _ = client.communicate(timeout=10)
            expect(client.returncode, 0, "fixture exit")
            expect(output, "", "extra callbacks")
            wait_for_roots(client, 0)
        finally:
            if client.poll() is None:
                client.kill()


def private_session(binary, registry):
    if os.environ.get("NUSKI_PRIVATE_ATSPI") != "1":
        raise RuntimeError("AT-SPI checks require the isolated launcher")
    os.environ["AT_SPI_BUS_ADDRESS"] = os.environ["DBUS_SESSION_BUS_ADDRESS"]
    with subprocess.Popen([registry]) as daemon:
        try:
            subprocess.run(["gdbus", "wait", "--session", "--timeout", "5", REGISTRY[0]],
                           check=True, timeout=10)
            expect(children(REGISTRY), [], "initial desktop")
            exercise(binary, "First", "Second")
            exercise(binary, "Second", "First")
        finally:
            daemon.terminate()


def main(binary):
    tools = ("Xvfb", "xvfb-run", "xauth", "dbus-run-session", "dbus-daemon", "gdbus")
    missing = [tool for tool in tools if not shutil.which(tool)]
    paths = "/usr/libexec:/usr/lib:/usr/lib/at-spi2-core:/usr/lib64:/usr/local/libexec"
    registry = shutil.which("at-spi2-registryd", path=paths + os.pathsep + os.environ["PATH"])
    if not registry:
        missing.append("at-spi2-registryd")
    if missing:
        print("AT-SPI desktop tests need " + ", ".join(missing))
        return 77
    with tempfile.TemporaryDirectory() as home:
        # Start with no desktop, X authority, Wayland socket, bus or session manager.
        keep = ("PATH", "ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS")
        env = {key: os.environ[key] for key in keep if key in os.environ}
        env.update(HOME=home, XDG_RUNTIME_DIR=home, XDG_CONFIG_HOME=home, XDG_CACHE_HOME=home,
                   XDG_DATA_HOME=home, NO_AT_BRIDGE="1", NUSKI_PRIVATE_ATSPI="1",
                   MESA_SHADER_CACHE_DISABLE="true")
        # A GLX reset on the last disconnect can race temporary home cleanup.
        command = ["xvfb-run", "-a", "-s", "-screen 0 1280x1024x24 -noreset",
                   "dbus-run-session", "--", sys.executable, "-I",
                   str(Path(__file__).resolve()), str(Path(binary).resolve()), "--private", registry]
        return int(subprocess.call(command, env=env, cwd=home) != 0)


if __name__ == "__main__":
    if sys.argv[2:3] == ["--private"]:
        private_session(sys.argv[1], sys.argv[3])
    else:
        sys.exit(main(sys.argv[1]))
