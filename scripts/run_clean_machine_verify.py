#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Run clean-machine, zero-checkout SDK verification inside rootless Podman."""

import argparse
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

DEFAULT_IMAGE = "localhost/nuski-clean-verify:24.04"
BASE_IMAGE = "ubuntu:24.04"
ALLOWED_STANDARDS = frozenset({"20", "23"})
CONSUMER_PACKAGES = (
    "cmake",
    "ninja-build",
    "g++",
    "clang",
    "python3",
    "openssh-client",
    "binutils",
    "fonts-dejavu-core",
    "libvulkan1",
    "mesa-vulkan-drivers",
    "ca-certificates",
)


def containerfile_text() -> str:
    packages = " ".join(CONSUMER_PACKAGES)
    return (
        f"FROM {BASE_IMAGE}\n"
        "ENV DEBIAN_FRONTEND=noninteractive\n"
        "RUN apt-get update \\\n"
        f"    && apt-get install -y --no-install-recommends {packages} \\\n"
        "    && rm -rf /var/lib/apt/lists/*\n"
        "WORKDIR /work\n"
    )


def validate_release_filename(name: str, flag: str) -> str:
    if not name or name in {".", ".."} or Path(name).name != name:
        raise ValueError(f"{flag} must be a plain filename inside --release-dir: {name!r}")
    if any(sep in name for sep in ("/", "\\", "\x00")):
        raise ValueError(f"{flag} must not contain path separators: {name!r}")
    return name


def parse_compilers(raw: str) -> list[str]:
    compilers = [item.strip() for item in raw.split(",") if item.strip()]
    if not compilers:
        raise ValueError("--compilers must specify at least one compiler")
    for compiler in compilers:
        if any(ch.isspace() or ch == "\x00" for ch in compiler):
            raise ValueError(f"Invalid compiler name: {compiler!r}")
    return compilers


def parse_standards(raw: str) -> list[str]:
    standards = [item.strip() for item in raw.split(",") if item.strip()]
    if not standards:
        raise ValueError("--standards must specify at least one C++ standard")
    invalid = [std for std in standards if std not in ALLOWED_STANDARDS]
    if invalid:
        raise ValueError(f"Unsupported C++ standard(s): {', '.join(invalid)}")
    return standards


def build_image_command(image: str, containerfile: Path, context_dir: Path) -> list[str]:
    return [
        "podman",
        "build",
        "--tag",
        image,
        "-f",
        str(containerfile),
        str(context_dir),
    ]


def build_verify_args(args: argparse.Namespace, compiler: str, standard: str, skip_demos: bool) -> list[str]:
    cmd = [
        "--archive",
        f"/release/{args.archive}",
        "--allowed-signers",
        "/trust/allowed_signers",
        "--compiler",
        compiler,
        "--cxx-standard",
        standard,
        "--jobs",
        str(args.jobs),
    ]
    if args.sums:
        cmd.extend(["--sums", f"/release/{args.sums}"])
    if args.kind:
        cmd.extend(["--kind", args.kind])
    if args.cross_check_ssh:
        cmd.append("--cross-check-ssh")
    if skip_demos:
        cmd.append("--skip-demos")
    return cmd


def build_run_command(args: argparse.Namespace, verify_args: list[str]) -> list[str]:
    return [
        "podman",
        "run",
        "--rm",
        "--network=none",
        "--tmpfs",
        "/work:rw,exec,mode=1777",
        "-e",
        "TMPDIR=/work",
        "-e",
        "HOME=/work",
        "-w",
        "/work",
        "-v",
        f"{args.release_dir.resolve()}:/release:ro",
        "-v",
        f"{args.allowed_signers.resolve()}:/trust/allowed_signers:ro",
        "-v",
        f"{args.verifier.resolve()}:/trust/verify_sdk.py:ro",
        args.image,
        "python3",
        "/trust/verify_sdk.py",
        *verify_args,
    ]


def require_podman() -> None:
    if shutil.which("podman") is None:
        raise ValueError("podman executable not found in PATH")


def validate_verify_inputs(args: argparse.Namespace) -> None:
    required = {
        "--release-dir": args.release_dir,
        "--archive": args.archive,
        "--allowed-signers": args.allowed_signers,
        "--verifier": args.verifier,
    }
    missing = [flag for flag, value in required.items() if not value]
    if missing:
        raise ValueError(f"Missing required verification argument(s): {', '.join(missing)}")
    validate_release_filename(args.archive, "--archive")
    if args.sums is not None:
        validate_release_filename(args.sums, "--sums")
    if args.jobs < 1:
        raise ValueError("--jobs must be at least 1")
    if not args.dry_run:
        _check_existing_paths(args)


def _check_existing_paths(args: argparse.Namespace) -> None:
    if not args.release_dir.is_dir():
        raise ValueError(f"Release directory does not exist: {args.release_dir}")
    if not (args.release_dir / args.archive).is_file():
        raise ValueError(f"Archive not found in release directory: {args.archive}")
    if args.sums and not (args.release_dir / args.sums).is_file():
        raise ValueError(f"Checksum file not found in release directory: {args.sums}")
    if not args.allowed_signers.is_file():
        raise ValueError(f"Allowed signers file does not exist: {args.allowed_signers}")
    if not args.verifier.is_file():
        raise ValueError(f"Verifier script does not exist: {args.verifier}")


def prepare_image(image: str, dry_run: bool) -> int:
    if dry_run:
        cmd = build_image_command(image, Path("Containerfile"), Path("."))
        print(shlex.join(cmd))
        print(containerfile_text(), end="")
        return 0
    require_podman()
    with tempfile.TemporaryDirectory(prefix="nuski-clean-image-") as tmp:
        context_dir = Path(tmp)
        containerfile = context_dir / "Containerfile"
        containerfile.write_text(containerfile_text(), encoding="utf-8")
        cmd = build_image_command(image, containerfile, context_dir)
        print(f"Building clean verification image: {image}")
        return subprocess.run(cmd, check=False).returncode


def run_verification(args: argparse.Namespace) -> int:
    validate_verify_inputs(args)
    compilers = parse_compilers(args.compilers)
    standards = parse_standards(args.standards)
    if not args.dry_run:
        require_podman()
    pairs = [(compiler, standard) for compiler in compilers for standard in standards]
    for index, (compiler, standard) in enumerate(pairs):
        skip_demos = args.skip_demos or index > 0
        verify_args = build_verify_args(args, compiler, standard, skip_demos)
        cmd = build_run_command(args, verify_args)
        if args.dry_run:
            print(shlex.join(cmd))
            continue
        print(f"[{index + 1}/{len(pairs)}] Verifying with {compiler} (C++{standard})")
        rc = subprocess.run(cmd, check=False).returncode
        if rc != 0:
            return rc
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prepare-image", action="store_true", help="Build cached clean toolchain image")
    parser.add_argument("--image", default=DEFAULT_IMAGE, help=f"Container image tag (default: {DEFAULT_IMAGE})")
    parser.add_argument("--release-dir", type=Path, help="Host release directory mounted at /release:ro")
    parser.add_argument("--archive", help="Archive filename inside --release-dir")
    parser.add_argument("--allowed-signers", type=Path, help="Public allowed_signers mounted at /trust/allowed_signers:ro")
    parser.add_argument("--verifier", type=Path, help="Standalone verify_sdk.py mounted at /trust/verify_sdk.py:ro")
    parser.add_argument("--sums", help="Optional SHA256SUMS filename inside --release-dir")
    parser.add_argument("--kind", choices=("auto", "sdk", "apps", "source"), help="Optional archive kind override")
    parser.add_argument("--compilers", default="g++,clang++", help="Comma-separated compilers (default: g++,clang++)")
    parser.add_argument("--standards", default="20,23", help="Comma-separated C++ standards (default: 20,23)")
    parser.add_argument("--jobs", type=int, default=2, help="Build parallelism inside the container (default: 2)")
    parser.add_argument("--skip-demos", action="store_true", help="Skip headless demo audits on all pairs")
    parser.add_argument("--cross-check-ssh", action="store_true", help="Pass --cross-check-ssh to verify_sdk.py")
    parser.add_argument("--dry-run", action="store_true", help="Print planned podman commands without executing")
    return parser


def has_verify_flags(args: argparse.Namespace) -> bool:
    return any((args.release_dir, args.archive, args.allowed_signers, args.verifier, args.sums))


def main() -> int:
    args = build_parser().parse_args()
    try:
        if not args.image or args.image.startswith("-") or any(ch.isspace() for ch in args.image):
            raise ValueError(f"Invalid container image tag: {args.image!r}")
        if args.prepare_image:
            rc = prepare_image(args.image, args.dry_run)
            if rc != 0 or not has_verify_flags(args):
                return rc
        return run_verification(args)
    except (OSError, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
