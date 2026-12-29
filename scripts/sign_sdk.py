#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Sign Nuski release artifacts with OpenSSH SSHSIG v1 Ed25519 via ssh-keygen."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys

DEFAULT_NAMESPACE = "nuski-release"


def sha256_file(path: Path) -> str:
    """Compute lowercase 64-hex SHA-256 digest of a file."""
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def validate_namespace(namespace: str) -> str:
    """Ensure the signing namespace is non-empty and free of whitespace."""
    if not namespace or any(ch.isspace() for ch in namespace):
        raise ValueError(f"Invalid SSHSIG namespace: {namespace!r}")
    return namespace


def require_ssh_keygen() -> str:
    """Locate the ssh-keygen executable on PATH."""
    exe = shutil.which("ssh-keygen")
    if exe is None:
        raise FileNotFoundError("ssh-keygen not found on PATH")
    return exe


def validate_artifacts(artifacts: list[Path]) -> list[Path]:
    """Resolve and validate artifact file paths."""
    resolved: list[Path] = []
    for raw in artifacts:
        path = raw.resolve()
        if not path.is_file():
            raise FileNotFoundError(f"Artifact not found: {raw}")
        resolved.append(path)
    return resolved


def sign_file(key: Path, artifact: Path, namespace: str = DEFAULT_NAMESPACE) -> Path:
    """Produce detached <artifact>.sig using ssh-keygen -Y sign without reading key."""
    validate_namespace(namespace)
    if not key.exists():
        raise FileNotFoundError(f"Signing key path not found: {key}")
    sig_path = artifact.with_name(artifact.name + ".sig")
    if sig_path.exists():
        sig_path.unlink()
    cmd = [require_ssh_keygen(), "-Y", "sign", "-f", str(key), "-n", namespace, str(artifact)]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip()
        raise RuntimeError(f"ssh-keygen -Y sign failed for {artifact.name}: {detail}")
    if not sig_path.is_file() or sig_path.stat().st_size == 0:
        raise RuntimeError(f"ssh-keygen did not produce signature: {sig_path}")
    return sig_path


def write_sums_file(artifacts: list[Path], sums_path: Path) -> Path:
    """Write sorted '<sha256>  <filename>\\n' lines for all artifacts."""
    seen: set[str] = set()
    rows: list[tuple[str, str]] = []
    for path in artifacts:
        if path.name in seen:
            raise ValueError(f"Duplicate artifact filename for SHA256SUMS: {path.name}")
        seen.add(path.name)
        rows.append((path.name, sha256_file(path)))
    rows.sort(key=lambda item: item[0])
    sums_path.parent.mkdir(parents=True, exist_ok=True)
    body = "".join(f"{digest}  {name}\n" for name, digest in rows)
    sums_path.write_bytes(body.encode("utf-8"))
    return sums_path


def load_verify_sdk():
    """Import sibling scripts/verify_sdk.py without altering global sys.path."""
    module_path = Path(__file__).resolve().with_name("verify_sdk.py")
    spec = importlib.util.spec_from_file_location("nuski_verify_sdk", module_path)
    if spec is None or spec.loader is None:
        raise ImportError(f"Cannot load verify_sdk from {module_path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def verify_produced(
    artifacts: list[Path],
    sums_path: Path | None,
    allowed_signers: Path,
    namespace: str,
    cross_check_ssh: bool,
) -> list[dict]:
    """Post-verify all newly signed artifacts and optional SHA256SUMS via verify_sdk."""
    verifier = load_verify_sdk()
    results: list[dict] = []
    for path in artifacts:
        sig_path = path.with_name(path.name + ".sig")
        results.append(verifier.verify_sshsig_file(
            path, sig_path, allowed_signers,
            namespace=namespace, cross_check_ssh=cross_check_ssh,
        ))
    if sums_path is not None:
        sums_sig_info = None
        for path in artifacts:
            sums_res = verifier.verify_sums_file(
                path, sums_path, allowed_signers,
                namespace=namespace, cross_check_ssh=cross_check_ssh,
            )
            sums_sig_info = sums_res["sumsSignature"]
        if sums_sig_info is not None:
            results.append(sums_sig_info)
    return results


def sign_artifacts(
    key: Path,
    artifacts: list[Path],
    namespace: str = DEFAULT_NAMESPACE,
    write_sums: Path | None = None,
    verify_with: Path | None = None,
    cross_check_ssh: bool = False,
) -> dict:
    """Sign one or more artifacts, optionally generate and sign SHA256SUMS, and verify."""
    validate_namespace(namespace)
    resolved_key = key.resolve()
    resolved_files = validate_artifacts(artifacts)
    signatures = [str(sign_file(resolved_key, path, namespace)) for path in resolved_files]
    sums_path: Path | None = None
    sums_sig: str | None = None
    if write_sums is not None:
        sums_path = write_sums_file(resolved_files, write_sums.resolve())
        sums_sig = str(sign_file(resolved_key, sums_path, namespace))
    verified = None
    if verify_with is not None:
        verified = verify_produced(
            resolved_files, sums_path, verify_with.resolve(), namespace, cross_check_ssh
        )
    return {
        "namespace": namespace,
        "signatures": signatures,
        "sums": str(sums_path) if sums_path else None,
        "sumsSignature": sums_sig,
        "verified": verified,
    }


def build_parser() -> argparse.ArgumentParser:
    """Construct the signing CLI parser."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", nargs="+", type=Path, help="Release artifact(s) to sign")
    parser.add_argument("-f", "--key", required=True, type=Path, help="Signing key path for ssh-keygen -Y sign")
    parser.add_argument("-n", "--namespace", default=DEFAULT_NAMESPACE, help="SSHSIG namespace (default: nuski-release)")
    parser.add_argument("--write-sums", type=Path, help="Write sorted SHA256SUMS to path and sign <path>.sig")
    parser.add_argument("--verify-with", type=Path, help="Verify produced signatures against allowed_signers")
    parser.add_argument("--cross-check-ssh", action="store_true", help="Also run ssh-keygen -Y verify when --verify-with is set")
    parser.add_argument("--json", action="store_true", help="Emit JSON signing summary")
    return parser


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    args = build_parser().parse_args(argv)
    try:
        report = sign_artifacts(
            key=args.key,
            artifacts=args.artifacts,
            namespace=args.namespace,
            write_sums=args.write_sums,
            verify_with=args.verify_with,
            cross_check_ssh=args.cross_check_ssh,
        )
    except Exception as exc:
        print(f"Signing failed: {exc}", file=sys.stderr)
        return 1
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        for sig in report["signatures"]:
            print(f"Signed {sig}")
        if report["sumsSignature"]:
            print(f"Signed {report['sumsSignature']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
