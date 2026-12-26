# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Build a standalone app and all public headers against a fresh Release install."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import package_sdk


def run(*command):
    subprocess.run(command, check=True)


def check_distribution_preset(work, compiler):
    build = work / "distribution"
    subprocess.run(["cmake", "--preset", "sdk", "-B", build, f"-DCMAKE_CXX_COMPILER={compiler}"],
                   cwd=ROOT, check=True)
    metadata = json.loads((build / "nuski-sdk.json").read_bytes())
    expected = {"configuration": "Release", "tests": "OFF", "gallery": "ON", "lto": "OFF"}
    if any(metadata[key] != value for key, value in expected.items()):
        raise ValueError(f"Unexpected distribution settings {metadata}")
    commands = (build / "compile_commands.json").read_bytes()
    for flag in (b"NUSKI_TEST_FONT", b"NUSKI_TEST_PASTEBOARD", b"-flto", b" /GL "):
        if flag in commands:
            raise ValueError(f"Distribution build contains {flag!r}")


def install(build, work):
    prefix = work / "install"
    artifact = package_sdk.package(Path(build), Path(build) / "packages")
    digest = artifact.with_suffix(".zip.sha256").read_text().split()[0]
    if package_sdk.checksum(artifact) != digest:
        raise ValueError("SDK checksum mismatch")
    with zipfile.ZipFile(artifact) as archive:
        archive.extractall(prefix)
    configs = list(prefix.rglob("NuskiConfig.cmake"))
    if len(configs) != 1:
        raise ValueError(f"Expected one installed Nuski package, found {configs}")
    return configs[0].parent


def consumer(work, package, compiler, generator):
    app = work / "app"
    build = work / "consumer"
    sdk = work / "install/share/nuski"
    run(sys.executable, sdk / "scripts/nuski_scaffold.py", "new-app", "nuski_consumer", "--out", app)
    run("cmake", "-G", generator, "-S", ROOT / "tests/sdk", "-B", build,
        f"-DNUSKI_EXAMPLES={(sdk / 'examples').as_posix()}",
        f"-DNuski_DIR={package.as_posix()}", f"-DSTARTER={app.as_posix()}", f"-DCMAKE_CXX_COMPILER={compiler}",
        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_COMPILE_WARNING_AS_ERROR=ON")
    run("cmake", "--build", build, "--parallel", "2")
    for name in ("app/nuski_consumer", "frozen_consumer", "installed_settings"):
        executable = build / (name + (".exe" if sys.platform == "win32" else ""))
        raw = subprocess.check_output([executable, "--headless-audit"], text=True)
        report = json.loads(raw)
        if not report["passed"] or report["violations"]:
            raise ValueError(f"{name} audit failed {report}")
        print(f"{name} passed its headless audit ({executable.stat().st_size} bytes)")


def main(build, compiler, generator):
    with tempfile.TemporaryDirectory(prefix="nuski sdk ") as tmp:
        work = Path(tmp)
        check_distribution_preset(work, compiler)
        consumer(work, install(build, work), compiler, generator)


if __name__ == "__main__":
    main(*sys.argv[1:])
