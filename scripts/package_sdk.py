#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Stage a relocatable SDK and create a deterministic archive of its files."""

import argparse
import hashlib
import json
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
DEMOS = ("nuski_settings", "nuski_gallery", "nuski_gallery_apex")


def checksum(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def archive(prefix, output):
    # Do not inherit the host's timestamps, umask, filesystem order or OS ID.
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as sdk:
        for path in sorted(prefix.rglob("*")):
            if path.is_symlink():
                raise ValueError(f"Unexpected SDK symlink {path}")
            if path.is_file():
                relative = path.relative_to(prefix)
                entry = zipfile.ZipInfo(relative.as_posix())
                entry.create_system = 3
                entry.external_attr = (0o100755 if relative.parts[0] == "bin" else 0o100644) << 16
                entry.compress_type = zipfile.ZIP_DEFLATED
                with path.open("rb") as src, sdk.open(entry, "w") as dst:
                    shutil.copyfileobj(src, dst, 1024 * 1024)


def verify_stage(prefix, version):
    for header in (ROOT / "include").rglob("*.h*"):
        if header.is_file() and header.read_bytes() != (prefix / header.relative_to(ROOT)).read_bytes():
            raise ValueError(f"Incorrect installed header {header.name}")
    versions = list(prefix.rglob("NuskiConfigVersion.cmake"))
    if len(versions) != 1 or f'set(PACKAGE_VERSION "{version}")' not in versions[0].read_text():
        raise ValueError("Unexpected CMake package version")
    notices = prefix / "share/licenses/Nuski"
    for file in ("LICENSE", "THIRD_PARTY_NOTICES.md", "LICENSING.md", "COMMERCIAL-LICENSE.md"):
        if (notices / file).read_bytes() != (ROOT / file).read_bytes():
            raise ValueError(f"Incorrect notice {file}")
    for config in prefix.rglob("*.cmake"):
        if ROOT.as_posix() in config.read_text(encoding="utf-8"):
            raise ValueError(f"Non-relocatable CMake file {config.name}")


def copy_assets(prefix):
    share = prefix / "share/nuski"
    terms = prefix / "share/licenses/Nuski"
    for name in ("llms.txt", "AGENTS.md", "README.md", "docs/nuski_api_spec.json",
                 "scripts/nuski_api.py", "scripts/nuski_mcp.py", "scripts/nuski_scaffold.py"):
        (share / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / name, share / name)
    for doc in (ROOT / "docs").glob("*.md"):
        shutil.copyfile(doc, share / "docs" / doc.name)
    for name in ("minimal_starter", "settings"):
        source = ROOT / "examples" / name
        for item in source.iterdir():
            if item.is_file() and item.suffix in ("", ".cpp", ".h", ".txt"):
                dest = share / "examples" / name / item.name
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(item, dest)
    shutil.copytree(ROOT / "LICENSES", terms / "LICENSES", dirs_exist_ok=True)
    (terms / "legal").mkdir(exist_ok=True)
    shutil.copyfile(ROOT / "legal/COMMERCIAL-EULA.md", terms / "legal/COMMERCIAL-EULA.md")


def stage_demos(build, prefix):
    dest = prefix / "bin"
    dest.mkdir(exist_ok=True)
    for name in DEMOS:
        binary = name + (".exe" if sys.platform == "win32" else "")
        target = dest / binary
        shutil.copy2(build / binary, target)
        if sys.platform == "linux":
            subprocess.run(["strip", "--strip-unneeded", target], check=True)
        subprocess.run([target, "--headless-audit"], stdout=subprocess.DEVNULL, check=True, timeout=90)


def package(build, output):
    metadata = json.loads((build / "nuski-sdk.json").read_bytes())
    version, config = metadata["version"], metadata["configuration"]
    if config not in ("Release", "RelWithDebInfo"):
        raise ValueError("Package a Release or RelWithDebInfo Ninja build")
    target = f'{platform.system()}-{platform.machine()}-{metadata["compiler"]}-{config}'
    name = re.sub(r"[^A-Za-z0-9_.-]", "-", f"nuski-{version}-{target}").lower()
    output.mkdir(parents=True, exist_ok=True)
    result = output / (name + ".zip")
    with tempfile.TemporaryDirectory(dir=output) as work:
        prefix = Path(work) / "stage"
        subprocess.run(["cmake", "--install", build, "--config", config, "--prefix", prefix],
                       check=True, stdout=subprocess.DEVNULL)
        verify_stage(prefix, version)
        copy_assets(prefix)
        shutil.copyfile(build / "nuski-sdk.json", prefix / "nuski-sdk.json")
        if metadata["gallery"] == "ON":
            stage_demos(build, prefix)
        staged = Path(work) / result.name
        archive(prefix, staged)
        staged.replace(result)
    result.with_suffix(".zip.sha256").write_bytes(f"{checksum(result)}  {result.name}\n".encode())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    print(package(args.build.resolve(), (args.output or args.build / "packages").resolve()))


if __name__ == "__main__":
    main()
