# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Exercise clipboard ownership and interoperability between isolated processes."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import uuid


def exchange(executable, peer=None):
    name = "nuski-test-" + uuid.uuid4().hex
    mode = "peer" if peer else "write"
    reader = [peer, name] if peer else [executable, "read", name]
    env = dict(os.environ, NUSKI_ISOLATED_CLIPBOARD="private") if peer else None
    with tempfile.TemporaryDirectory() as work:
        with subprocess.Popen([executable, mode, name], cwd=work, env=env) as writer:
            try:
                deadline = time.monotonic() + 15
                while not (Path(work) / "ready").exists():
                    if writer.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError("The first process could not publish its clipboard")
                    time.sleep(0.025)
                subprocess.run(reader, cwd=work, env=env, check=True, timeout=15)
            finally:
                (Path(work) / "done").touch()
            if writer.wait(timeout=10) != 0:
                raise RuntimeError("The writer failed to verify ownership or the clipboard reply")


def main(binary):
    if sys.platform == "linux":
        if not all(shutil.which(cmd) for cmd in ("xvfb-run", "xauth", "Xvfb")):
            return 77
        env = dict(os.environ, WAYLAND_DISPLAY="", DBUS_SESSION_BUS_ADDRESS="", NUSKI_ISOLATED_CLIPBOARD="1")
        env.pop("WAYLAND_SOCKET", None)
        return subprocess.call(["xvfb-run", "-a", sys.executable, __file__, binary, "--private"], env=env)
    if sys.platform == "win32" and os.environ.get("NUSKI_ISOLATED_CLIPBOARD") not in ("private", "1"):
        raise RuntimeError("Requires a dedicated Windows test session")
    exchange(binary)
    return 0


if __name__ == "__main__":
    if sys.argv[2:] == ["--private"]:
        exchange(sys.argv[1])
    elif sys.argv[2:3] == ["--peer"] and sys.platform in ("darwin", "win32"):
        exchange(sys.argv[1], sys.argv[3])
    else:
        raise SystemExit(main(sys.argv[1]))
