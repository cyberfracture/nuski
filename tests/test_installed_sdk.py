# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Build a standalone app and all public headers against a fresh Release install."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def run(*command):
    subprocess.run(command, check=True)


def install(build, work):
    prefix = work / "install"
    run("cmake", "--install", build, "--config", "Release", "--prefix", prefix)
    configs = list(prefix.rglob("NuskiConfig.cmake"))
    if len(configs) != 1:
        raise ValueError(f"Expected one installed Nuski package, found {configs}")
    return configs[0].parent


def consumer(work, package, compiler, generator):
    app = work / "app"
    build = work / "consumer"
    run(sys.executable, ROOT / "scripts/nuski_scaffold.py", "new-app", "nuski_consumer", "--out", app)
    run("cmake", "-G", generator, "-S", ROOT / "tests/sdk", "-B", build,
        f"-DNuski_DIR={package}", f"-DSTARTER={app}", f"-DCMAKE_CXX_COMPILER={compiler}",
        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_COMPILE_WARNING_AS_ERROR=ON")
    run("cmake", "--build", build, "--parallel", "2")
    executable = "nuski_consumer.exe" if sys.platform == "win32" else "nuski_consumer"
    raw = subprocess.check_output([build / "app" / executable, "--headless-audit"], text=True)
    report = json.loads(raw)
    if report["passed"] is not True or report["violations"]:
        raise ValueError(f"Installed app audit failed {report}")
    print("Installed starter passed its headless audit")


def main(build, compiler, generator):
    with tempfile.TemporaryDirectory(prefix="nuski sdk ") as tmp:
        work = Path(tmp)
        consumer(work, install(build, work), compiler, generator)


if __name__ == "__main__":
    main(*sys.argv[1:])
