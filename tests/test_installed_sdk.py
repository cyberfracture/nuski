# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Build and consume the actual distribution ZIP in a separate, relocated tree."""

import argparse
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


def check_metadata(metadata, lto):
    expected = {"configuration": "Release", "tests": "OFF", "gallery": "ON", "lto": lto}
    if any(metadata[key] != value for key, value in expected.items()):
        raise ValueError(f"Unexpected distribution settings {metadata}")


def distribution(parent, compiler):
    build = parent / "distribution"
    subprocess.run(["cmake", "--preset", "sdk", "-B", build, f"-DCMAKE_CXX_COMPILER={compiler}",
                    "-DCMAKE_COMPILE_WARNING_AS_ERROR=ON"], cwd=ROOT, check=True)
    check_metadata(json.loads((build / "nuski-sdk.json").read_bytes()), "OFF")
    commands = (build / "compile_commands.json").read_bytes()
    for flag in (b"NUSKI_TEST_FONT", b"NUSKI_TEST_PASTEBOARD", b"-flto", b" /GL "):
        if flag in commands:
            raise ValueError(f"Distribution build contains {flag!r}")
    run("cmake", "--build", build, "--parallel", "2")
    return package_sdk.package(build, parent / "packages")


def check_digest(artifact):
    expected = f"{package_sdk.checksum(artifact)}  {artifact.name}"
    if artifact.with_suffix(".zip.sha256").read_text().strip() != expected:
        raise ValueError("SDK checksum or filename mismatch")


def executable(path):
    return path.with_suffix(".exe") if sys.platform == "win32" else path


def audit(binary):
    raw = subprocess.check_output([binary, "--headless-audit"], cwd=binary.parent, timeout=90)
    report = json.loads(raw)
    if not report["passed"] or report.get("violations"):
        raise ValueError(f"{binary.name} audit failed {report}")
    print(f"{binary.name} passed its headless audit ({binary.stat().st_size} bytes)")


def install(artifact, work, lto):
    prefix = work / "install"
    check_digest(artifact)
    with zipfile.ZipFile(artifact) as archive:
        archive.extractall(prefix)
        for demo in package_sdk.DEMOS:
            binary = executable(prefix / "bin" / demo)
            mode = archive.getinfo(binary.relative_to(prefix).as_posix()).external_attr >> 16
            if not mode & 0o100:
                raise ValueError(f"{demo} lacks the ZIP executable flag")
            binary.chmod(0o755)
    metadata = json.loads((prefix / "nuski-sdk.json").read_bytes())
    check_metadata(metadata, lto)
    package_sdk.verify_stage(prefix, metadata["version"])
    if metadata.get("schemaVersion") != 1 or not metadata.get("files"):
        raise ValueError("Missing v1 file manifest in nuski-sdk.json")
    for name in package_sdk.DEMOS:
        audit(executable(prefix / "bin" / name))
    configs = list(prefix.rglob("NuskiConfig.cmake"))
    if len(configs) != 1:
        raise ValueError(f"Expected one installed Nuski package, found {configs}")
    return configs[0].parent


def consumer(work, package, compiler, generator):
    app = work / "app"
    build = work / "consumer"
    sdk = work / "install/share/nuski"
    run(sys.executable, sdk / "scripts/qt_migration.py", "--help")
    run(sys.executable, sdk / "scripts/nuski_scaffold.py", "new-app", "nuski_consumer", "--out", app)
    run("cmake", "-G", generator, "-S", ROOT / "tests/sdk", "-B", build,
        f"-DNUSKI_EXAMPLES={(sdk / 'examples').as_posix()}",
        f"-DNuski_DIR={package.as_posix()}", f"-DSTARTER={app.as_posix()}", f"-DCMAKE_CXX_COMPILER={compiler}",
        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_COMPILE_WARNING_AS_ERROR=ON")
    run("cmake", "--build", build, "--parallel", "2")
    run(executable(build / "installed_composition"))
    run(executable(build / "frozen_v050"))
    run(executable(build / "frozen_v060"))
    run(executable(build / "frozen_v070"))
    run(executable(build / "frozen_v080"))
    run(executable(build / "frozen_v090"))
    run(executable(build / "frozen_v100"))
    run(executable(build / "frozen_v110"))
    run(executable(build / "frozen_v120"))
    run(executable(build / "frozen_v130"))
    run(executable(build / "frozen_v140"))
    for name in ("app/nuski_consumer", "frozen_consumer", "frozen_app", "installed_settings"):
        audit(executable(build / name))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Quality build directory or existing SDK ZIP")
    parser.add_argument("compiler")
    parser.add_argument("generator", default="Ninja", nargs="?")
    parser.add_argument("--lto", action="store_true", help="Check an explicitly packaged LTO ZIP")
    args = parser.parse_args()
    source = args.source.resolve()
    artifact = distribution(source, args.compiler) if source.is_dir() else source
    with tempfile.TemporaryDirectory(prefix="nuski sdk ") as tmp:
        work = Path(tmp)
        package = install(artifact, work, "ON" if args.lto else "OFF")
        consumer(work, package, args.compiler, args.generator)


if __name__ == "__main__":
    main()
