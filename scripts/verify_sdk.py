#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Standalone zero-checkout Nuski release signature and SDK/archive verifier."""

from __future__ import annotations

import argparse
import base64
import binascii
from datetime import datetime, timezone
from fnmatch import fnmatchcase
import hashlib
import hmac
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile

DEFAULT_NAMESPACE = "nuski-release"
SSHSIG_MAGIC = b"SSHSIG"
SSHSIG_VERSION = 1
SSHSIG_HASH_ALG = "sha512"
SSHSIG_BEGIN = "-----BEGIN SSH SIGNATURE-----"
SSHSIG_END = "-----END SSH SIGNATURE-----"
ED25519_KEYTYPE = "ssh-ed25519"
KNOWN_KEYTYPE_PREFIXES = ("ssh-", "ecdsa-", "sk-ssh-", "sk-ecdsa-")

# RFC 8032 Ed25519 curve parameters.
ED25519_P = (1 << 255) - 19
ED25519_L = (1 << 252) + 27742317777372353535851937790883648493
ED25519_D = (-121665 * pow(121666, ED25519_P - 2, ED25519_P)) % ED25519_P
ED25519_I = pow(2, (ED25519_P - 1) // 4, ED25519_P)
ED25519_IDENTITY = (0, 1, 1, 0)
ED25519_BY = (4 * pow(5, ED25519_P - 2, ED25519_P)) % ED25519_P
ED25519_BX = (
    15112221349535400772501151409588531511454012693041857206046113283949847762202
)
ED25519_BASE = (ED25519_BX, ED25519_BY, 1, (ED25519_BX * ED25519_BY) % ED25519_P)

SHA256_HEX_RE = re.compile(r"^[0-9a-f]{64}$")
DRIVE_PREFIX_RE = re.compile(r"^[A-Za-z]:")
FORBIDDEN_FIXTURES = frozenset({"test_sans.ttf", "ofl-1.1.txt", "test_sans.ttf.license"})
LEAK_TOKENS = (
    "/" + "home" + "/",
    "/" + "Users" + "/",
    "\\" + "Users" + "\\",
    "link" + "ula",
)
TEXT_SCAN_SUFFIXES = frozenset({
    ".cmake", ".json", ".md", ".txt", ".py", ".h", ".hpp",
    ".cpp", ".c", ".in", ".pc", ".yml", ".yaml", ".cfg",
})
TEXT_SCAN_NAMES = frozenset({"license", "readme", "allowed_signers"})

COMMON_REQUIRED_NOTICES = (
    "LICENSE",
    "LICENSING.md",
    "COMMERCIAL-LICENSE.md",
    "THIRD_PARTY_NOTICES.md",
    "legal/COMMERCIAL-EULA.md",
    "LICENSES/Unicode-3.0.txt",
    "LICENSES/LicenseRef-Nuski-Commercial.txt",
    "LICENSES/GPL-3.0-only.txt",
)
SDK_EXTRA_NOTICES = (
    "LICENSES/MIT.txt",
    "LICENSES/MIT-0.txt",
)
SOURCE_REQUIRED_NOTICES = (
    "LICENSE",
    "LICENSING.md",
    "COMMERCIAL-LICENSE.md",
    "THIRD_PARTY_NOTICES.md",
)

LINUX_DT_NEEDED_ALLOWLIST = frozenset({
    "libstdc++.so.6",
    "libm.so.6",
    "libgcc_s.so.1",
    "libc.so.6",
})
MACOS_ALLOWED_LIBS = frozenset({
    "/usr/lib/libSystem.B.dylib",
    "/usr/lib/libc++.1.dylib",
    "/usr/lib/libobjc.A.dylib",
})
MACHO_MAGICS = frozenset({
    b"\xcf\xfa\xed\xfe",
    b"\xfe\xed\xfa\xcf",
    b"\xce\xfa\xed\xfe",
    b"\xfe\xed\xfa\xce",
    b"\xca\xfe\xba\xbe",
    b"\xbe\xba\xfe\xca",
})
WINDOWS_ALLOWED_DLLS = frozenset({
    "advapi32.dll", "bcrypt.dll", "cfgmgr32.dll", "combase.dll", "comctl32.dll",
    "comdlg32.dll", "concrt140.dll", "crypt32.dll", "d2d1.dll", "d3d12.dll",
    "d3dcompiler_47.dll", "dbghelp.dll", "dwmapi.dll", "dwrite.dll", "dxgi.dll",
    "gdi32.dll", "imm32.dll", "iphlpapi.dll", "kernel32.dll", "msimg32.dll",
    "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "msvcp140_atomic_wait.dll",
    "msvcp140_codecvt_ids.dll", "msvcrt.dll", "ntdll.dll", "ole32.dll",
    "oleaut32.dll", "opengl32.dll", "powrprof.dll", "propsys.dll", "rpcrt4.dll",
    "secur32.dll", "setupapi.dll", "shcore.dll", "shell32.dll", "shlwapi.dll",
    "ucrtbase.dll", "uiautomationcore.dll", "user32.dll", "uxtheme.dll",
    "vcruntime140.dll", "vcruntime140_1.dll", "vcruntime140_threads.dll",
    "version.dll", "windowscodecs.dll", "winhttp.dll", "winmm.dll", "ws2_32.dll",
})
WINDOWS_ALLOWED_PREFIXES = (
    "api-ms-win-crt-",
    "api-ms-win-core-",
    "ext-ms-win-",
)
TIMESTAMP_FORMATS = {
    8: "%Y%m%d",
    12: "%Y%m%d%H%M",
    14: "%Y%m%d%H%M%S",
}


class VerificationError(Exception):
    """Raised when signature, archive, binary, or consumer verification fails."""


# ---------------------------------------------------------------------------
# Pure Python RFC 8032 Ed25519 Verification
# ---------------------------------------------------------------------------

def ed_add(p1: tuple[int, int, int, int], p2: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    """Complete unified addition on Ed25519 in extended coordinates."""
    x1, y1, z1, t1 = p1
    x2, y2, z2, t2 = p2
    a = ((y1 - x1) * (y2 - x2)) % ED25519_P
    b = ((y1 + x1) * (y2 + x2)) % ED25519_P
    c = (t1 * 2 * ED25519_D * t2) % ED25519_P
    d_val = (z1 * 2 * z2) % ED25519_P
    e = (b - a) % ED25519_P
    f = (d_val - c) % ED25519_P
    g = (d_val + c) % ED25519_P
    h = (b + a) % ED25519_P
    return ((e * f) % ED25519_P, (g * h) % ED25519_P, (f * g) % ED25519_P, (e * h) % ED25519_P)


def ed_mul(point: tuple[int, int, int, int], scalar: int) -> tuple[int, int, int, int]:
    """Scalar multiplication on Ed25519."""
    result = ED25519_IDENTITY
    current = point
    k = scalar
    while k > 0:
        if k & 1:
            result = ed_add(result, current)
        current = ed_add(current, current)
        k >>= 1
    return result


def ed_mul8(point: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    """Multiply a curve point by the Ed25519 cofactor 8."""
    doubled = ed_add(point, point)
    quad = ed_add(doubled, doubled)
    return ed_add(quad, quad)


def ed_equal(p1: tuple[int, int, int, int], p2: tuple[int, int, int, int]) -> bool:
    """Compare two extended coordinates points for projective equality."""
    x1, y1, z1, _ = p1
    x2, y2, z2, _ = p2
    return (x1 * z2 - x2 * z1) % ED25519_P == 0 and (y1 * z2 - y2 * z1) % ED25519_P == 0


def ed_recover_x(y: int, sign: int) -> int | None:
    """Recover canonical x coordinate from y and sign bit, or None if invalid."""
    y2 = (y * y) % ED25519_P
    u = (y2 - 1) % ED25519_P
    v = (ED25519_D * y2 + 1) % ED25519_P
    x2 = (u * pow(v, ED25519_P - 2, ED25519_P)) % ED25519_P
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (ED25519_P + 3) // 8, ED25519_P)
    if (x * x - x2) % ED25519_P != 0:
        x = (x * ED25519_I) % ED25519_P
    if (x * x - x2) % ED25519_P != 0:
        return None
    return ED25519_P - x if (x & 1) != sign else x


def ed_decode_point(raw: bytes) -> tuple[int, int, int, int] | None:
    """Decode a canonical 32-byte Ed25519 point encoding."""
    if len(raw) != 32:
        return None
    encoded = int.from_bytes(raw, "little")
    sign = encoded >> 255
    y = encoded & ((1 << 255) - 1)
    if y >= ED25519_P:
        return None
    x = ed_recover_x(y, sign)
    if x is None:
        return None
    return (x, y, 1, (x * y) % ED25519_P)


def ed_is_small_order(point: tuple[int, int, int, int]) -> bool:
    """Return True if point lies in the small-order torsion subgroup (8*P == O)."""
    return ed_equal(ed_mul8(point), ED25519_IDENTITY)


def ed25519_verify(public_key: bytes, message: bytes, signature: bytes) -> bool:
    """Verify an RFC 8032 Ed25519 signature with canonical checks and cofactor 8."""
    if len(public_key) != 32 or len(signature) != 64:
        return False
    r_bytes = signature[:32]
    s_int = int.from_bytes(signature[32:], "little")
    if s_int >= ED25519_L:
        return False
    point_a = ed_decode_point(public_key)
    point_r = ed_decode_point(r_bytes)
    if point_a is None or point_r is None or ed_is_small_order(point_a):
        return False
    k_digest = hashlib.sha512(r_bytes + public_key + message).digest()
    k_int = int.from_bytes(k_digest, "little") % ED25519_L
    lhs = ed_mul8(ed_mul(ED25519_BASE, s_int))
    rhs = ed_mul8(ed_add(point_r, ed_mul(point_a, k_int)))
    return ed_equal(lhs, rhs)


# ---------------------------------------------------------------------------
# OpenSSH SSHSIG v1 & allowed_signers Parsing / Verification
# ---------------------------------------------------------------------------

def ssh_pack_string(data: bytes) -> bytes:
    """Encode an SSH wire-format length-prefixed byte string."""
    return struct.pack(">I", len(data)) + data


def ssh_read_string(buf: bytes, offset: int) -> tuple[bytes, int]:
    """Read an SSH wire-format length-prefixed byte string."""
    if offset + 4 > len(buf):
        raise VerificationError("Truncated SSH wire string length")
    length = struct.unpack_from(">I", buf, offset)[0]
    start = offset + 4
    end = start + length
    if end > len(buf):
        raise VerificationError("Truncated SSH wire string payload")
    return buf[start:end], end


def parse_ssh_ed25519_pubkey(blob: bytes) -> bytes:
    """Parse an SSH wire-encoded ssh-ed25519 public key into 32 raw bytes."""
    key_type, offset = ssh_read_string(blob, 0)
    raw_key, offset = ssh_read_string(blob, offset)
    if offset != len(blob):
        raise VerificationError("Trailing bytes in SSH public key blob")
    if key_type != ED25519_KEYTYPE.encode("ascii"):
        raise VerificationError(f"Unsupported SSH public key type: {key_type!r}")
    point = ed_decode_point(raw_key)
    if point is None or ed_is_small_order(point):
        raise VerificationError("Invalid or small-order Ed25519 public key bytes")
    return raw_key


def parse_ssh_ed25519_sig(blob: bytes) -> bytes:
    """Parse an SSH wire-encoded ssh-ed25519 signature into 64 raw bytes."""
    sig_type, offset = ssh_read_string(blob, 0)
    raw_sig, offset = ssh_read_string(blob, offset)
    if offset != len(blob):
        raise VerificationError("Trailing bytes in SSH signature blob")
    if sig_type != ED25519_KEYTYPE.encode("ascii"):
        raise VerificationError(f"Unsupported SSH signature type: {sig_type!r}")
    if len(raw_sig) != 64:
        raise VerificationError("Invalid Ed25519 signature length")
    return raw_sig


def ssh_pubkey_fingerprint(ssh_wire_pubkey: bytes) -> str:
    """Format an SSH SHA-256 public key fingerprint like ssh-keygen -lf."""
    digest = hashlib.sha256(ssh_wire_pubkey).digest()
    encoded = base64.b64encode(digest).decode("ascii").rstrip("=")
    return f"SHA256:{encoded}"


def decode_sshsig_armor(sig_text: str) -> bytes:
    """Decode PEM-style OpenSSH SSHSIG armor strictly."""
    lines = [line.strip() for line in sig_text.splitlines() if line.strip()]
    if len(lines) < 3 or lines[0] != SSHSIG_BEGIN or lines[-1] != SSHSIG_END:
        raise VerificationError("Malformed SSH signature armor markers")
    body = lines[1:-1]
    if any(line in (SSHSIG_BEGIN, SSHSIG_END) for line in body):
        raise VerificationError("Nested or multiple SSH signature armor blocks")
    try:
        return base64.b64decode("".join(body), validate=True)
    except (binascii.Error, ValueError) as exc:
        raise VerificationError("Invalid base64 in SSH signature") from exc


def parse_sshsig(sig_text: str) -> dict:
    """Parse an armored OpenSSH SSHSIG v1 Ed25519 signature."""
    blob = decode_sshsig_armor(sig_text)
    if len(blob) < 10 or blob[:6] != SSHSIG_MAGIC:
        raise VerificationError("Invalid SSHSIG magic preamble")
    version = struct.unpack_from(">I", blob, 6)[0]
    if version != SSHSIG_VERSION:
        raise VerificationError(f"Unsupported SSHSIG version: {version}")
    pubkey_blob, offset = ssh_read_string(blob, 10)
    ns_bytes, offset = ssh_read_string(blob, offset)
    reserved, offset = ssh_read_string(blob, offset)
    hash_alg_bytes, offset = ssh_read_string(blob, offset)
    sig_blob, offset = ssh_read_string(blob, offset)
    if offset != len(blob):
        raise VerificationError("Trailing bytes in SSHSIG payload")
    try:
        namespace = ns_bytes.decode("utf-8")
        hash_alg = hash_alg_bytes.decode("ascii")
    except UnicodeDecodeError as exc:
        raise VerificationError("Invalid text encoding in SSHSIG metadata") from exc
    if not namespace:
        raise VerificationError("Empty namespace in SSHSIG signature")
    return {
        "pubkey_blob": pubkey_blob,
        "pubkey_raw": parse_ssh_ed25519_pubkey(pubkey_blob),
        "namespace": namespace,
        "reserved": reserved,
        "hash_algorithm": hash_alg,
        "signature_raw": parse_ssh_ed25519_sig(sig_blob),
    }


def is_split_char(ch: str, sep: str | None) -> bool:
    """Return True if ch acts as a separator for the requested split mode."""
    return ch.isspace() if sep is None else ch == sep


def flush_token(tokens: list[str], current: list[str], keep_empty: bool) -> None:
    """Append accumulated token characters if non-empty or empty tokens are kept."""
    if current or keep_empty:
        tokens.append("".join(current))
        current.clear()


def split_respecting_quotes(line: str, sep: str | None = None) -> list[str]:
    """Split a string on whitespace (sep=None) or a single char outside double quotes."""
    tokens: list[str] = []
    current: list[str] = []
    in_quotes = False
    for ch in line:
        if ch == '"':
            in_quotes = not in_quotes
            current.append(ch)
        elif not in_quotes and is_split_char(ch, sep):
            flush_token(tokens, current, sep is not None)
        else:
            current.append(ch)
    if in_quotes:
        raise VerificationError("Unterminated quote in allowed_signers entry")
    flush_token(tokens, current, sep is not None)
    return tokens


def unquote_option(value: str) -> str:
    """Strip matching surrounding double quotes from an option value."""
    if len(value) >= 2 and value[0] == '"' and value[-1] == '"':
        return value[1:-1]
    return value


def parse_signer_option_item(item: str, options: dict) -> None:
    """Apply one comma-separated allowed_signers option item."""
    if item == "cert-authority":
        options["cert_authority"] = True
        return
    if "=" not in item:
        raise VerificationError(f"Unknown allowed_signers option: {item!r}")
    key, raw_val = item.split("=", 1)
    val = unquote_option(raw_val)
    if key == "namespaces":
        options["namespaces"] = [p for p in val.split(",") if p] if val else []
    elif key in ("valid-after", "valid-before"):
        options[key] = val
    else:
        raise VerificationError(f"Unsupported allowed_signers option: {key!r}")


def parse_signer_options(options_str: str) -> dict:
    """Parse OpenSSH allowed_signers options column."""
    options: dict = {"cert_authority": False, "namespaces": None}
    if not options_str:
        return options
    for item in split_respecting_quotes(options_str, sep=","):
        if item:
            parse_signer_option_item(item, options)
    return options


def is_ssh_keytype_token(token: str) -> bool:
    """Return True if token looks like an OpenSSH public key algorithm name."""
    return "=" not in token and '"' not in token and token.startswith(KNOWN_KEYTYPE_PREFIXES)


def extract_signer_columns(tokens: list[str], line_no: int) -> tuple[list[str], str, str, str]:
    """Extract (principals, options_str, key_type, key_b64) from tokenized line."""
    if len(tokens) < 3:
        raise VerificationError(f"Malformed allowed_signers line {line_no}")
    principals = [p for p in tokens[0].split(",") if p]
    if not principals:
        raise VerificationError(f"Empty principal in allowed_signers line {line_no}")
    if is_ssh_keytype_token(tokens[1]):
        return principals, "", tokens[1], tokens[2]
    if len(tokens) >= 4 and is_ssh_keytype_token(tokens[2]):
        return principals, tokens[1], tokens[2], tokens[3]
    raise VerificationError(f"Missing SSH key type on allowed_signers line {line_no}")


def parse_allowed_signer_line(line: str, line_no: int) -> dict | None:
    """Parse one non-comment line of an OpenSSH allowed_signers file."""
    tokens = split_respecting_quotes(line)
    principals, options_str, key_type, key_b64 = extract_signer_columns(tokens, line_no)
    options = parse_signer_options(options_str)
    if options["cert_authority"] or key_type != ED25519_KEYTYPE:
        return None
    try:
        key_blob = base64.b64decode(key_b64, validate=True)
    except (binascii.Error, ValueError) as exc:
        raise VerificationError(f"Invalid base64 key on allowed_signers line {line_no}") from exc
    return {
        "principals": principals,
        "options": options,
        "pubkey_blob": key_blob,
        "pubkey_raw": parse_ssh_ed25519_pubkey(key_blob),
        "fingerprint": ssh_pubkey_fingerprint(key_blob),
    }


def parse_allowed_signers(text: str) -> list[dict]:
    """Parse all ssh-ed25519 entries from an OpenSSH allowed_signers file."""
    entries: list[dict] = []
    for line_no, raw in enumerate(text.splitlines(), start=1):
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            continue
        parsed = parse_allowed_signer_line(stripped, line_no)
        if parsed is not None:
            entries.append(parsed)
    return entries


def pattern_list_matches(patterns: list[str], value: str) -> bool:
    """Match value against OpenSSH comma-pattern semantics with ! negation."""
    matched = False
    for pattern in patterns:
        if pattern.startswith("!"):
            if fnmatchcase(value, pattern[1:]):
                return False
        elif fnmatchcase(value, pattern):
            matched = True
    return matched


def namespace_allowed(patterns: list[str] | None, namespace: str) -> bool:
    """Return True if signer's namespaces option allows the given namespace."""
    if patterns is None:
        return True
    return pattern_list_matches(patterns, namespace)


def parse_ssh_timestamp(value: str) -> datetime:
    """Parse an OpenSSH valid-after/valid-before timestamp into UTC datetime."""
    is_utc = value.endswith("Z")
    digits = value[:-1] if is_utc else value
    fmt = TIMESTAMP_FORMATS.get(len(digits))
    if fmt is None or not digits.isdigit():
        raise VerificationError(f"Invalid allowed_signers timestamp: {value!r}")
    parsed = datetime.strptime(digits, fmt)
    if is_utc:
        return parsed.replace(tzinfo=timezone.utc)
    return parsed.astimezone(timezone.utc)


def timestamp_in_window(options: dict) -> bool:
    """Check optional valid-after and valid-before constraints against UTC now."""
    now = datetime.now(timezone.utc)
    if "valid-after" in options and now < parse_ssh_timestamp(options["valid-after"]):
        return False
    if "valid-before" in options and now > parse_ssh_timestamp(options["valid-before"]):
        return False
    return True


def signer_matches(entry: dict, pubkey_raw: bytes, namespace: str, principal: str | None) -> bool:
    """Check whether one allowed_signers entry authorizes the signature."""
    if not hmac.compare_digest(entry["pubkey_raw"], pubkey_raw):
        return False
    if not namespace_allowed(entry["options"]["namespaces"], namespace):
        return False
    if not timestamp_in_window(entry["options"]):
        return False
    if principal is not None and not pattern_list_matches(entry["principals"], principal):
        return False
    return True


def match_allowed_signer(
    signers: list[dict],
    pubkey_raw: bytes,
    namespace: str,
    principal: str | None,
) -> dict:
    """Find an authorizing entry in allowed_signers or raise VerificationError."""
    for entry in signers:
        if signer_matches(entry, pubkey_raw, namespace, principal):
            return entry
    raise VerificationError(
        f"Signing key is not authorized for namespace {namespace!r} in allowed_signers"
    )


def build_sshsig_signed_data(
    namespace: str,
    reserved: bytes,
    hash_alg: str,
    file_hash: bytes,
) -> bytes:
    """Construct the PROTOCOL.sshsig signed payload over prehashed message bytes."""
    return b"".join((
        SSHSIG_MAGIC,
        ssh_pack_string(namespace.encode("utf-8")),
        ssh_pack_string(reserved),
        ssh_pack_string(hash_alg.encode("ascii")),
        ssh_pack_string(file_hash),
    ))


def hash_file(path: Path, algorithm: str) -> bytes:
    """Stream a file in 1 MiB chunks and return raw digest bytes."""
    digest = hashlib.new(algorithm)
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.digest()


def sha512_file(path: Path) -> bytes:
    """Compute raw 64-byte SHA-512 digest of a file."""
    return hash_file(path, "sha512")


def sha256_file(path: Path) -> str:
    """Compute lowercase 64-hex SHA-256 digest of a file."""
    return hash_file(path, "sha256").hex()


def cross_check_ssh_keygen(
    file_path: Path,
    sig_path: Path,
    allowed_signers_path: Path,
    principal: str,
    namespace: str,
) -> bool:
    """Cross-verify an SSHSIG signature using ssh-keygen -Y verify if installed."""
    ssh_keygen = shutil.which("ssh-keygen")
    if ssh_keygen is None:
        return False
    # Win32-OpenSSH ssh-keygen -Y verify hangs reading >64 KiB from stdin;
    # keep full pure-Python RFC 8032 verification and cross-check small files
    # (such as SHA256SUMS) on Windows while cross-checking all sizes on POSIX.
    if sys.platform == "win32" and file_path.stat().st_size > 32768:
        return False
    identity = principal.replace("*", "nuski").replace("?", "x")
    cmd = [
        ssh_keygen, "-Y", "verify",
        "-f", str(allowed_signers_path),
        "-I", identity,
        "-n", namespace,
        "-s", str(sig_path),
    ]
    try:
        with file_path.open("rb") as stream:
            proc = subprocess.run(cmd, stdin=stream, capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired as exc:
        raise VerificationError(f"ssh-keygen -Y verify timed out for {file_path.name}") from exc
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip()
        raise VerificationError(f"ssh-keygen -Y verify failed: {detail}")
    return True


def read_utf8_file(path: Path, label: str) -> str:
    """Read a required UTF-8 text file or raise VerificationError."""
    if not path.is_file():
        raise VerificationError(f"Missing {label}: {path}")
    try:
        return path.read_text(encoding="utf-8")
    except UnicodeDecodeError as exc:
        raise VerificationError(f"Invalid UTF-8 in {label}: {path.name}") from exc


def verify_sshsig_file(
    file_path: Path,
    sig_path: Path,
    allowed_signers_path: Path,
    namespace: str = DEFAULT_NAMESPACE,
    principal: str | None = None,
    cross_check_ssh: bool = False,
) -> dict:
    """Verify a detached SSHSIG v1 Ed25519 signature over file_path."""
    if not file_path.is_file():
        raise VerificationError(f"Missing signed file: {file_path}")
    parsed = parse_sshsig(read_utf8_file(sig_path, "detached signature"))
    if parsed["namespace"] != namespace:
        raise VerificationError(
            f"Signature namespace mismatch: expected {namespace!r}, got {parsed['namespace']!r}"
        )
    if parsed["hash_algorithm"] != SSHSIG_HASH_ALG:
        raise VerificationError(f"Unsupported SSHSIG hash algorithm: {parsed['hash_algorithm']!r}")
    signers = parse_allowed_signers(read_utf8_file(allowed_signers_path, "allowed_signers file"))
    matched = match_allowed_signer(signers, parsed["pubkey_raw"], namespace, principal)
    payload = build_sshsig_signed_data(
        parsed["namespace"], parsed["reserved"], parsed["hash_algorithm"], sha512_file(file_path)
    )
    if not ed25519_verify(parsed["pubkey_raw"], payload, parsed["signature_raw"]):
        raise VerificationError(f"Invalid Ed25519 signature for {file_path.name}")
    verified_principal = principal or matched["principals"][0]
    ssh_checked = cross_check_ssh and cross_check_ssh_keygen(
        file_path, sig_path, allowed_signers_path, verified_principal, namespace
    )
    return {
        "file": file_path.name,
        "principal": verified_principal,
        "fingerprint": matched["fingerprint"],
        "namespace": namespace,
        "sshKeygenCrossChecked": ssh_checked,
    }


# ---------------------------------------------------------------------------
# Checksum Sidecar & Signed SHA256SUMS Verification
# ---------------------------------------------------------------------------

def parse_checksum_line(line: str, source_name: str) -> tuple[str, str]:
    """Parse one '<sha256>  <filename>' line strictly."""
    match = re.fullmatch(r"([0-9a-fA-F]{64}) [ *](.+)", line)
    if match is None:
        raise VerificationError(f"Malformed checksum line in {source_name}: {line!r}")
    digest = match.group(1).lower()
    filename = match.group(2).strip()
    if "/" in filename or "\\" in filename or not filename:
        raise VerificationError(f"Unsafe filename in {source_name}: {filename!r}")
    return digest, filename


def parse_checksum_file(path: Path) -> dict[str, str]:
    """Parse all entries from a SHA-256 checksum file, rejecting duplicates."""
    if not path.is_file():
        raise VerificationError(f"Missing checksum file: {path}")
    entries: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        digest, filename = parse_checksum_line(line, path.name)
        if filename in entries:
            raise VerificationError(f"Duplicate entry for {filename!r} in {path.name}")
        entries[filename] = digest
    if not entries:
        raise VerificationError(f"Empty checksum file: {path.name}")
    return entries


def verify_sha256_sidecar(archive: Path, sha256_path: Path) -> str:
    """Verify an archive against its single-entry .sha256 sidecar file."""
    entries = parse_checksum_file(sha256_path)
    if len(entries) != 1 or archive.name not in entries:
        raise VerificationError(f"Sidecar {sha256_path.name} does not match {archive.name}")
    actual = sha256_file(archive)
    if not hmac.compare_digest(actual, entries[archive.name]):
        raise VerificationError(f"SHA-256 mismatch for {archive.name} against {sha256_path.name}")
    return actual


def verify_sums_file(
    archive: Path,
    sums_path: Path,
    allowed_signers_path: Path,
    namespace: str = DEFAULT_NAMESPACE,
    sums_sig_path: Path | None = None,
    cross_check_ssh: bool = False,
) -> dict:
    """Verify SHA256SUMS.sig and confirm archive matches its SHA256SUMS entry."""
    sig_path = sums_sig_path or sums_path.with_name(sums_path.name + ".sig")
    sig_info = verify_sshsig_file(
        sums_path, sig_path, allowed_signers_path,
        namespace=namespace, cross_check_ssh=cross_check_ssh,
    )
    entries = parse_checksum_file(sums_path)
    if archive.name not in entries:
        raise VerificationError(f"{archive.name} not listed in {sums_path.name}")
    actual = sha256_file(archive)
    if not hmac.compare_digest(actual, entries[archive.name]):
        raise VerificationError(f"SHA-256 mismatch for {archive.name} against {sums_path.name}")
    return {"sha256": actual, "sumsSignature": sig_info}


# ---------------------------------------------------------------------------
# Safe ZIP & Source Tarball Inspection / Extraction
# ---------------------------------------------------------------------------

def validate_path_segments(parts: list[str], raw_name: str, check_forbidden: bool) -> None:
    """Reject empty, dot, parent traversal, or forbidden fixture path segments."""
    for part in parts:
        if part in ("", ".", ".."):
            raise VerificationError(f"Path traversal or dot segment rejected: {raw_name!r}")
    if check_forbidden and parts[-1].lower() in FORBIDDEN_FIXTURES:
        raise VerificationError(f"Forbidden test fixture in archive: {raw_name}")


def validate_archive_relpath(raw_name: str, check_forbidden: bool = True) -> tuple[str, bool]:
    """Validate an archive member path, returning (normalized_posix, is_dir)."""
    if not raw_name or "\x00" in raw_name or "\\" in raw_name:
        raise VerificationError(f"Unsafe archive path: {raw_name!r}")
    is_dir = raw_name.endswith("/")
    cleaned = raw_name[:-1] if is_dir else raw_name
    if not cleaned or cleaned.startswith("/") or DRIVE_PREFIX_RE.match(cleaned):
        raise VerificationError(f"Absolute archive path rejected: {raw_name!r}")
    parts = cleaned.split("/")
    validate_path_segments(parts, raw_name, check_forbidden)
    return "/".join(parts), is_dir


def validate_zip_mode(info: zipfile.ZipInfo, is_dir: bool) -> int:
    """Validate Unix file mode in ZipInfo, rejecting symlinks and special files."""
    mode = info.external_attr >> 16
    file_type = stat.S_IFMT(mode)
    if stat.S_ISLNK(mode):
        raise VerificationError(f"Symlink rejected in ZIP archive: {info.filename}")
    if file_type not in (0, stat.S_IFREG, stat.S_IFDIR):
        raise VerificationError(f"Special file rejected in ZIP archive: {info.filename}")
    if not is_dir and file_type == stat.S_IFDIR:
        raise VerificationError(f"Directory mode on non-directory ZIP entry: {info.filename}")
    if is_dir and file_type == stat.S_IFREG:
        raise VerificationError(f"Regular file mode on directory ZIP entry: {info.filename}")
    return mode


def register_parent_dirs(
    path: str,
    dir_cases: dict[str, str],
    file_lowers: set[str],
) -> None:
    """Track implicit parent directory casings and reject file/dir collisions."""
    parts = path.split("/")[:-1]
    for depth in range(1, len(parts) + 1):
        parent = "/".join(parts[:depth])
        key = parent.lower()
        if key in file_lowers:
            raise VerificationError(f"File/directory path collision in archive: {parent}")
        prev = dir_cases.get(key)
        if prev is not None and prev != parent:
            raise VerificationError(f"Case-colliding directory in archive: {prev} vs {parent}")
        dir_cases[key] = parent


def check_path_collisions(entries: list[tuple[str, bool]]) -> None:
    """Reject duplicate, case-colliding, or file/dir-colliding archive paths."""
    seen_exact: set[str] = set()
    seen_lower: dict[str, str] = {}
    dir_cases: dict[str, str] = {}
    file_lowers: set[str] = set()
    for path, is_dir in entries:
        key = path.lower()
        if path in seen_exact:
            raise VerificationError(f"Duplicate archive entry: {path}")
        if key in seen_lower:
            raise VerificationError(f"Case-colliding archive entry: {seen_lower[key]} vs {path}")
        seen_exact.add(path)
        seen_lower[key] = path
        if is_dir:
            dir_cases[key] = path
        else:
            file_lowers.add(key)
    for path, _ in entries:
        register_parent_dirs(path, dir_cases, file_lowers)


def inspect_zip_safe(zip_path: Path) -> dict[str, int]:
    """Inspect a ZIP archive before extraction and return {posix_path: unix_mode}."""
    entries: list[tuple[str, bool]] = []
    file_modes: dict[str, int] = {}
    with zipfile.ZipFile(zip_path, "r") as zf:
        for info in zf.infolist():
            rel, is_dir = validate_archive_relpath(info.filename, check_forbidden=True)
            mode = validate_zip_mode(info, is_dir)
            entries.append((rel, is_dir))
            if not is_dir:
                file_modes[rel] = mode
    check_path_collisions(entries)
    if not file_modes:
        raise VerificationError(f"Empty ZIP archive: {zip_path.name}")
    return file_modes


def write_zip_member(
    zf: zipfile.ZipFile,
    info: zipfile.ZipInfo,
    dest_root: Path,
    rel: str,
    mode: int,
) -> None:
    """Safely extract one validated regular file member from a ZIP."""
    target = (dest_root / rel).resolve()
    try:
        target.relative_to(dest_root)
    except ValueError as exc:
        raise VerificationError(f"Extraction escaped destination root: {rel}") from exc
    target.parent.mkdir(parents=True, exist_ok=True)
    with zf.open(info, "r") as src, target.open("wb") as dst:
        shutil.copyfileobj(src, dst, 1024 * 1024)
    if os.name == "posix":
        target.chmod(0o755 if (mode & 0o100) else 0o644)


def extract_zip_safe(zip_path: Path, dest: Path) -> dict[str, int]:
    """Validate and safely extract a ZIP archive into dest."""
    file_modes = inspect_zip_safe(zip_path)
    dest.mkdir(parents=True, exist_ok=True)
    dest_root = dest.resolve()
    with zipfile.ZipFile(zip_path, "r") as zf:
        for info in zf.infolist():
            rel, is_dir = validate_archive_relpath(info.filename, check_forbidden=True)
            if is_dir:
                (dest_root / rel).mkdir(parents=True, exist_ok=True)
            else:
                write_zip_member(zf, info, dest_root, rel, file_modes[rel])
    return file_modes


def validate_tar_member(member: tarfile.TarInfo) -> tuple[str, bool]:
    """Validate one tar member type and relative path."""
    if member.issym() or member.islnk():
        raise VerificationError(f"Link rejected in source archive: {member.name}")
    if not (member.isfile() or member.isdir()):
        raise VerificationError(f"Unsupported tar member type: {member.name}")
    raw = member.name
    if member.isdir() and not raw.endswith("/"):
        raw += "/"
    return validate_archive_relpath(raw, check_forbidden=False)


def inspect_source_tar_safe(tar_path: Path) -> dict:
    """Inspect a deterministic source .tar.gz archive for safety and core notices."""
    entries: list[tuple[str, bool]] = []
    top_dirs: set[str] = set()
    files: set[str] = set()
    with tarfile.open(tar_path, "r:gz") as tf:
        for member in tf.getmembers():
            rel, is_dir = validate_tar_member(member)
            entries.append((rel, is_dir))
            top_dirs.add(rel.split("/", 1)[0])
            if not is_dir:
                files.add(rel)
    check_path_collisions(entries)
    if len(top_dirs) != 1:
        raise VerificationError(f"Expected single top-level directory in source archive, got {sorted(top_dirs)}")
    root_name = next(iter(top_dirs))
    missing = [n for n in SOURCE_REQUIRED_NOTICES if f"{root_name}/{n}" not in files]
    if missing:
        raise VerificationError(f"Missing required notices in source archive: {', '.join(missing)}")
    return {"topDir": root_name, "fileCount": len(files)}


# ---------------------------------------------------------------------------
# Manifest v1, License Notices & Leak Scanning
# ---------------------------------------------------------------------------

def parse_manifest_mode(raw_mode: object, rel: str) -> int:
    """Parse manifest entry mode from either an integer or an octal string."""
    if isinstance(raw_mode, int) and not isinstance(raw_mode, bool):
        return raw_mode
    if isinstance(raw_mode, str) and raw_mode.strip():
        cleaned = raw_mode.strip().removeprefix("0o").removeprefix("0O")
        try:
            return int(cleaned, 8)
        except ValueError as exc:
            raise VerificationError(f"Invalid octal mode {raw_mode!r} for {rel}") from exc
    raise VerificationError(f"Invalid mode field {raw_mode!r} for {rel}")


def verify_manifest_mode_exec(
    rel: str,
    raw_mode: object,
    is_bin: bool,
    zip_mode: int,
    zip_exec: bool,
) -> None:
    """Verify manifest mode field consistency with bin/* and ZIP mode."""
    m_exec = bool(parse_manifest_mode(raw_mode, rel) & 0o100)
    if is_bin and not m_exec:
        raise VerificationError(f"Binary lacks manifest executable mode: {rel}")
    if zip_mode and m_exec != zip_exec:
        raise VerificationError(f"Manifest/ZIP executable mode mismatch: {rel}")


def verify_entry_exec_bit(
    rel: str,
    file_path: Path,
    entry: dict,
    zip_modes: dict[str, int],
) -> None:
    """Verify executable bit expectations for bin/* and manifest mode fields."""
    is_bin = PurePosixPath(rel).parts[0] == "bin"
    zip_mode = zip_modes.get(rel, 0)
    zip_exec = bool(zip_mode & 0o100)
    if is_bin and not zip_exec:
        raise VerificationError(f"Binary lacks ZIP executable bit: {rel}")
    if "mode" in entry:
        verify_manifest_mode_exec(rel, entry["mode"], is_bin, zip_mode, zip_exec)
    if is_bin and os.name == "posix" and not (file_path.stat().st_mode & 0o100):
        raise VerificationError(f"Extracted binary is not executable: {rel}")


def is_non_negative_int(value: object) -> bool:
    """Return True if value is an exact non-negative integer (not a bool)."""
    return isinstance(value, int) and not isinstance(value, bool) and value >= 0


def parse_manifest_entry_fields(entry: object, manifest_name: str) -> tuple[str, int, str]:
    """Validate and extract (rel_path, size, sha256) from a manifest entry."""
    if not isinstance(entry, dict) or not isinstance(entry.get("path"), str):
        raise VerificationError("Malformed manifest file entry")
    rel, is_dir = validate_archive_relpath(entry["path"], check_forbidden=True)
    if is_dir or rel == manifest_name:
        raise VerificationError(f"Invalid path in {manifest_name}: {rel}")
    size = entry.get("bytes")
    if not is_non_negative_int(size):
        raise VerificationError(f"Invalid bytes value for {rel}")
    expected_hash = entry.get("sha256")
    if not isinstance(expected_hash, str) or not SHA256_HEX_RE.fullmatch(expected_hash):
        raise VerificationError(f"Invalid sha256 value for {rel}")
    return rel, int(size), expected_hash


def verify_manifest_entry(
    prefix: Path,
    entry: object,
    manifest_name: str,
    zip_modes: dict[str, int],
) -> str:
    """Validate one entry in manifest['files'] against the extracted file."""
    rel, size, expected_hash = parse_manifest_entry_fields(entry, manifest_name)
    file_path = prefix / rel
    if not file_path.is_file() or file_path.is_symlink():
        raise VerificationError(f"Manifest file missing from extracted tree: {rel}")
    if file_path.stat().st_size != size:
        raise VerificationError(f"File size mismatch for {rel}: expected {size}, got {file_path.stat().st_size}")
    if not hmac.compare_digest(sha256_file(file_path), expected_hash):
        raise VerificationError(f"SHA-256 mismatch for manifest entry: {rel}")
    verify_entry_exec_bit(rel, file_path, entry, zip_modes)
    return rel


def collect_extracted_files(prefix: Path, manifest_name: str) -> set[str]:
    """Collect all regular file relative POSIX paths excluding the manifest."""
    found: set[str] = set()
    for path in prefix.rglob("*"):
        if path.is_symlink():
            raise VerificationError(f"Unexpected symlink in extracted tree: {path}")
        if path.is_file():
            rel = path.relative_to(prefix).as_posix()
            if rel != manifest_name:
                found.add(rel)
    return found


def load_manifest_json(prefix: Path, manifest_name: str) -> dict:
    """Load and validate top-level schemaVersion and files[] list of a manifest."""
    raw = read_utf8_file(prefix / manifest_name, f"manifest {manifest_name}")
    try:
        manifest = json.loads(raw)
    except json.JSONDecodeError as exc:
        raise VerificationError(f"Invalid JSON in {manifest_name}: {exc}") from exc
    if not isinstance(manifest, dict) or manifest.get("schemaVersion") != 1:
        raise VerificationError(f"{manifest_name} must declare schemaVersion == 1")
    entries = manifest.get("files")
    if not isinstance(entries, list) or not entries:
        raise VerificationError(f"{manifest_name} must contain a non-empty files[] list")
    return manifest


def verify_manifest(prefix: Path, manifest_name: str, zip_modes: dict[str, int]) -> dict:
    """Verify nuski-sdk.json or nuski-apps.json schema v1 bidirectionally."""
    manifest = load_manifest_json(prefix, manifest_name)
    listed: set[str] = set()
    for item in manifest["files"]:
        rel = verify_manifest_entry(prefix, item, manifest_name, zip_modes)
        if rel in listed:
            raise VerificationError(f"Duplicate path in {manifest_name}: {rel}")
        listed.add(rel)
    actual = collect_extracted_files(prefix, manifest_name)
    extra = sorted(actual - listed)
    if extra:
        raise VerificationError(f"Unlisted files not in {manifest_name}: {', '.join(extra[:5])}")
    return manifest


def verify_licenses(prefix: Path, kind: str) -> None:
    """Verify required license notices exist and no forbidden fixtures exist."""
    notices_root = prefix / "share/licenses/Nuski"
    required = list(COMMON_REQUIRED_NOTICES)
    if kind == "sdk":
        required.extend(SDK_EXTRA_NOTICES)
    missing = [
        rel for rel in required
        if not (notices_root / rel).is_file() or (notices_root / rel).stat().st_size == 0
    ]
    if missing:
        raise VerificationError(f"Missing required license notices: {', '.join(missing)}")
    for path in prefix.rglob("*"):
        if path.name.lower() in FORBIDDEN_FIXTURES:
            raise VerificationError(f"Forbidden fixture present: {path.relative_to(prefix).as_posix()}")


def should_scan_text_file(path: Path) -> bool:
    """Return True if path should be scanned for leaked host paths or sibling tokens."""
    return path.suffix.lower() in TEXT_SCAN_SUFFIXES or path.name.lower() in TEXT_SCAN_NAMES


def scan_leaks(prefix: Path) -> None:
    """Scan extracted text, CMake, and JSON files for leaked host/build paths."""
    lower_tokens = tuple(tok.lower() for tok in LEAK_TOKENS)
    for path in sorted(prefix.rglob("*")):
        if not path.is_file() or not should_scan_text_file(path):
            continue
        text = path.read_text(encoding="utf-8", errors="replace").lower()
        for raw_tok, low_tok in zip(LEAK_TOKENS, lower_tokens):
            if low_tok in text:
                rel = path.relative_to(prefix).as_posix()
                raise VerificationError(f"Leaked path or forbidden token ({raw_tok!r}) in {rel}")


# ---------------------------------------------------------------------------
# Binary Import Audits (Linux ELF, macOS Mach-O, Windows Pure-Python PE)
# ---------------------------------------------------------------------------

def rva_to_file_offset(rva: int, sections: list[tuple[int, int, int, int]], data_len: int) -> int:
    """Convert a PE Relative Virtual Address to a validated raw file offset."""
    for _v_size, v_addr, raw_size, raw_ptr in sections:
        if raw_size and v_addr <= rva < v_addr + raw_size:
            offset = raw_ptr + (rva - v_addr)
            if offset < data_len:
                return offset
    raise VerificationError(f"PE RVA 0x{rva:x} outside raw section bounds")


def read_c_string(data: bytes, offset: int) -> str:
    """Read a NUL-terminated ASCII string from a binary buffer."""
    end = data.find(b"\x00", offset)
    if end == -1 or end == offset:
        raise VerificationError("Unterminated or empty DLL name in PE import table")
    return data[offset:end].decode("ascii", errors="strict")


def parse_pe_sections(data: bytes, table_off: int, count: int) -> list[tuple[int, int, int, int]]:
    """Parse PE section headers into (virtual_size, virtual_addr, raw_size, raw_ptr)."""
    sections: list[tuple[int, int, int, int]] = []
    for idx in range(count):
        off = table_off + idx * 40
        if off + 40 > len(data):
            raise VerificationError("Truncated PE section header")
        sections.append(struct.unpack_from("<IIII", data, off + 8))
    return sections


def parse_pe_import_rva(data: bytes, opt_off: int, opt_size: int) -> int:
    """Extract the Import Directory RVA from a PE32 or PE32+ optional header."""
    opt_end = opt_off + opt_size
    if opt_size < 2 or opt_end > len(data):
        raise VerificationError("Truncated PE optional header")
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic == 0x10B:
        rva_count_off, import_dir_off = opt_off + 92, opt_off + 104
    elif magic == 0x20B:
        rva_count_off, import_dir_off = opt_off + 108, opt_off + 120
    else:
        raise VerificationError(f"Unknown PE optional header magic: 0x{magic:x}")
    if import_dir_off + 8 > opt_end:
        raise VerificationError("Truncated PE data directories")
    if struct.unpack_from("<I", data, rva_count_off)[0] < 2:
        return 0
    return struct.unpack_from("<I", data, import_dir_off)[0]


def read_pe_descriptor_dlls(
    data: bytes,
    import_rva: int,
    sections: list[tuple[int, int, int, int]],
) -> list[str]:
    """Walk IMAGE_IMPORT_DESCRIPTOR entries and return imported DLL names."""
    desc_off = rva_to_file_offset(import_rva, sections, len(data))
    dlls: list[str] = []
    while desc_off + 20 <= len(data):
        fields = struct.unpack_from("<IIIII", data, desc_off)
        if not any(fields):
            break
        if fields[3]:
            name_off = rva_to_file_offset(fields[3], sections, len(data))
            dlls.append(read_c_string(data, name_off))
        desc_off += 20
    return dlls


def read_pe_imports(path: Path) -> list[str]:
    """Read imported DLL names from a Windows PE32/PE32+ binary in pure Python."""
    data = path.read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise VerificationError(f"Not a valid PE binary: {path.name}")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise VerificationError(f"Invalid PE signature in {path.name}")
    num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    import_rva = parse_pe_import_rva(data, opt_off, opt_size)
    if import_rva == 0:
        return []
    sections = parse_pe_sections(data, opt_off + opt_size, num_sections)
    return read_pe_descriptor_dlls(data, import_rva, sections)


def validate_windows_dll(dll_name: str) -> bool:
    """Return True if a Windows DLL name is in the OS/UCRT/MSVC allowlist."""
    low = dll_name.lower()
    if low in WINDOWS_ALLOWED_DLLS:
        return True
    return low.endswith(".dll") and low.startswith(WINDOWS_ALLOWED_PREFIXES)


def audit_pe_binary(binary: Path) -> list[str]:
    """Audit imported DLLs of a Windows PE binary."""
    imports = read_pe_imports(binary)
    if not imports:
        raise VerificationError(f"No PE import table found in {binary.name}")
    disallowed = sorted({dll for dll in imports if not validate_windows_dll(dll)})
    if disallowed:
        raise VerificationError(f"Unapproved Windows DLL imports in {binary.name}: {', '.join(disallowed)}")
    return sorted({dll.lower() for dll in imports})


def check_elf_rpath(dynamic: str, name: str) -> None:
    """Reject ELF RPATH/RUNPATH entries referencing non-origin paths."""
    for entry in re.findall(r"\((?:RPATH|RUNPATH)\).*?\[([^\]]+)\]", dynamic):
        for part in entry.split(":"):
            if part and not part.startswith("$ORIGIN"):
                raise VerificationError(f"Disallowed ELF RPATH/RUNPATH {part!r} in {name}")


def audit_elf_binary(binary: Path) -> list[str]:
    """Audit DT_NEEDED and RPATH/RUNPATH of a Linux ELF binary via readelf -d."""
    readelf = shutil.which("readelf")
    if readelf is None:
        if sys.platform.startswith("linux"):
            raise VerificationError("readelf is required to audit Linux ELF binaries")
        return []
    proc = subprocess.run(
        [readelf, "-d", str(binary)],
        capture_output=True, text=True, check=False,
        env=dict(os.environ, LC_ALL="C"),
    )
    if proc.returncode != 0:
        raise VerificationError(f"readelf -d failed on {binary.name}: {proc.stderr.strip()}")
    needed = set(re.findall(r"\(NEEDED\).*?\[([^\]]+)\]", proc.stdout))
    if not needed:
        raise VerificationError(f"No DT_NEEDED entries found in {binary.name}")
    extra = sorted(needed - LINUX_DT_NEEDED_ALLOWLIST)
    if extra:
        raise VerificationError(f"Unapproved DT_NEEDED in {binary.name}: {', '.join(extra)}")
    check_elf_rpath(proc.stdout, binary.name)
    return sorted(needed)


def validate_macos_dep(dep: str) -> bool:
    """Return True if a macOS otool -L dependency is OS-only."""
    if ".." in dep:
        return False
    if dep in MACOS_ALLOWED_LIBS:
        return True
    return dep.startswith(("/System/Library/Frameworks/", "/usr/lib/system/"))


def parse_otool_deps(output: str) -> list[str]:
    """Extract linked dylib/framework paths from otool -L output."""
    deps: list[str] = []
    for raw in output.splitlines():
        line = raw.strip()
        if not line or line.endswith(":"):
            continue
        deps.append(line.split(" (", 1)[0].strip())
    return deps


def audit_macho_binary(binary: Path) -> list[str]:
    """Audit macOS Mach-O dependencies via otool -L and signature via codesign."""
    if sys.platform != "darwin":
        return []
    otool = subprocess.run(["otool", "-L", str(binary)], capture_output=True, text=True)
    if otool.returncode != 0:
        raise VerificationError(f"otool -L failed on {binary.name}: {otool.stderr.strip()}")
    deps = parse_otool_deps(otool.stdout)
    if not deps:
        raise VerificationError(f"No Mach-O dependencies listed for {binary.name}")
    bad = [dep for dep in deps if not validate_macos_dep(dep)]
    if bad:
        raise VerificationError(f"Unapproved macOS dependencies in {binary.name}: {', '.join(bad)}")
    cs = subprocess.run(["codesign", "--verify", "--strict", str(binary)], capture_output=True, text=True)
    if cs.returncode != 0:
        raise VerificationError(f"codesign --verify --strict failed on {binary.name}: {cs.stderr.strip()}")
    return deps


def audit_binary_imports(binary: Path) -> list[str]:
    """Detect binary format and run the corresponding import allowlist audit."""
    with binary.open("rb") as stream:
        magic = stream.read(4)
    if magic == b"\x7fELF":
        return audit_elf_binary(binary)
    if magic[:2] == b"MZ":
        return audit_pe_binary(binary)
    if magic in MACHO_MAGICS:
        return audit_macho_binary(binary)
    raise VerificationError(f"Unsupported binary format in bin/: {binary.name}")


def audit_binaries(prefix: Path) -> dict[str, list[str]]:
    """Audit every binary under prefix/bin/."""
    bin_dir = prefix / "bin"
    if not bin_dir.is_dir():
        return {}
    results: dict[str, list[str]] = {}
    for item in sorted(bin_dir.iterdir()):
        if item.is_file():
            results[item.name] = audit_binary_imports(item)
    return results


# ---------------------------------------------------------------------------
# Headless Demo Audits & Zero-Checkout SDK Relocation Consumer Verification
# ---------------------------------------------------------------------------

def run_headless_audit(binary: Path) -> dict:
    """Run '<binary> --headless-audit' and enforce passed=true and empty violations."""
    proc = subprocess.run(
        [str(binary), "--headless-audit"],
        cwd=binary.parent, capture_output=True, text=True, timeout=90,
    )
    if proc.returncode != 0:
        raise VerificationError(
            f"{binary.name} --headless-audit exited {proc.returncode}: {proc.stderr.strip()}"
        )
    try:
        report = json.loads(proc.stdout)
    except json.JSONDecodeError as exc:
        raise VerificationError(f"{binary.name} did not emit valid audit JSON: {exc}") from exc
    if report.get("passed") is not True or report.get("violations"):
        raise VerificationError(f"{binary.name} headless audit failed: {report}")
    return report


def audit_demo_binaries(prefix: Path) -> dict[str, bool]:
    """Run --headless-audit on every binary in prefix/bin/."""
    bin_dir = prefix / "bin"
    if not bin_dir.is_dir():
        return {}
    results: dict[str, bool] = {}
    for item in sorted(bin_dir.iterdir()):
        if item.is_file():
            run_headless_audit(item)
            results[item.name] = True
    return results


def find_nuski_cmake_dir(prefix: Path) -> Path:
    """Locate the unique NuskiConfig.cmake directory inside an extracted SDK."""
    configs = list(prefix.rglob("NuskiConfig.cmake"))
    if len(configs) != 1:
        raise VerificationError(f"Expected exactly 1 NuskiConfig.cmake, found {len(configs)}")
    return configs[0].parent


def run_checked(cmd: list[str], cwd: Path, label: str) -> subprocess.CompletedProcess:
    """Execute a subprocess with captured stderr on failure."""
    proc = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip()
        raise VerificationError(f"{label} failed (exit {proc.returncode}): {detail}")
    return proc


def cmake_configure_and_build(
    source: Path,
    build: Path,
    cmake_dir: Path,
    opts: dict,
    cwd: Path,
) -> None:
    """Configure and build a standalone CMake consumer strictly against cmake_dir."""
    cfg_cmd = [
        "cmake",
        "-G", opts["generator"],
        "-S", str(source),
        "-B", str(build),
        f"-DNuski_DIR={cmake_dir.as_posix()}",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_CXX_STANDARD={opts['cxx_standard']}",
        "-DCMAKE_CXX_STANDARD_REQUIRED=ON",
        "-DCMAKE_CXX_EXTENSIONS=OFF",
        "-DCMAKE_COMPILE_WARNING_AS_ERROR=ON",
    ]
    if opts.get("compiler"):
        cfg_cmd.append(f"-DCMAKE_CXX_COMPILER={opts['compiler']}")
    run_checked(cfg_cmd, cwd=cwd, label=f"CMake configure ({source.name})")
    build_cmd = [
        "cmake", "--build", str(build),
        "--config", "Release",
        "--parallel", str(opts["jobs"]),
    ]
    run_checked(build_cmd, cwd=cwd, label=f"CMake build ({source.name})")


def find_built_executable(build: Path, name: str) -> Path:
    """Locate a built executable across single-config and multi-config build dirs."""
    suffix = ".exe" if sys.platform == "win32" else ""
    candidates = [build / f"{name}{suffix}", build / "Release" / f"{name}{suffix}"]
    for cand in candidates:
        if cand.is_file():
            return cand
    raise VerificationError(f"Built executable not found: {name} in {build}")


def verify_prefix_a_starter(prefix_a: Path, work: Path, opts: dict) -> bool:
    """Scaffold minimal_starter from prefix A, build it, and run --headless-audit."""
    scaffold = prefix_a / "share/nuski/scripts/nuski_scaffold.py"
    if not scaffold.is_file():
        raise VerificationError("Missing share/nuski/scripts/nuski_scaffold.py in SDK")
    starter_src = work / "starter_src"
    starter_build = work / "starter_build"
    run_checked(
        [sys.executable, str(scaffold), "new-app", "nuski_starter_check", "--out", str(starter_src)],
        cwd=work, label="nuski_scaffold.py new-app",
    )
    cmake_dir_a = find_nuski_cmake_dir(prefix_a)
    cmake_configure_and_build(starter_src, starter_build, cmake_dir_a, opts, cwd=work)
    run_headless_audit(find_built_executable(starter_build, "nuski_starter_check"))
    return True


def verify_dx_api_tool(prefix_b: Path, work: Path) -> bool:
    """Verify share/nuski/scripts/nuski_api.py --symbol Widget from moved prefix B."""
    api_script = prefix_b / "share/nuski/scripts/nuski_api.py"
    if not api_script.is_file():
        raise VerificationError("Missing share/nuski/scripts/nuski_api.py in SDK")
    proc = run_checked(
        [sys.executable, str(api_script), "--symbol", "Widget"],
        cwd=work, label="nuski_api.py --symbol Widget",
    )
    if "Widget" not in proc.stdout:
        raise VerificationError("nuski_api.py --symbol Widget output missing Widget")
    return True


def verify_settings_consumer(prefix_b: Path, work: Path, cmake_dir_b: Path, opts: dict) -> bool:
    """Build and audit share/nuski/examples/settings against moved prefix B if present."""
    settings_dir = prefix_b / "share/nuski/examples/settings"
    if not (settings_dir / "CMakeLists.txt").is_file():
        return False
    settings_build = work / "settings_build"
    cmake_configure_and_build(settings_dir, settings_build, cmake_dir_b, opts, cwd=work)
    run_headless_audit(find_built_executable(settings_build, "nuski_settings"))
    return True


def collect_installed_headers(prefix_b: Path) -> list[str]:
    """Enumerate all public headers strictly inside moved prefix B's include/nuski."""
    include_root = prefix_b / "include"
    nuski_inc = include_root / "nuski"
    if not nuski_inc.is_dir():
        raise VerificationError("Missing include/nuski directory in moved SDK")
    headers = sorted(
        path.relative_to(include_root).as_posix()
        for path in nuski_inc.rglob("*")
        if path.is_file() and path.suffix in (".h", ".hpp")
    )
    if not headers:
        raise VerificationError("No public headers found under include/nuski")
    return headers


def generate_header_sweep_project(prefix_b: Path, project_dir: Path, cxx_standard: str) -> int:
    """Generate a standalone header-sweep CMake project from moved prefix B headers."""
    headers = collect_installed_headers(prefix_b)
    project_dir.mkdir(parents=True, exist_ok=True)
    sources: list[str] = []
    for idx, header in enumerate(headers):
        unit = f"unit_{idx:04d}.cpp"
        (project_dir / unit).write_text(f"#include <{header}>\n", encoding="utf-8")
        sources.append(unit)
    src_list = "\n  ".join(sources)
    cmake_text = (
        "cmake_minimum_required(VERSION 3.24)\n"
        "project(NuskiHeaderSweep LANGUAGES CXX)\n"
        f"set(CMAKE_CXX_STANDARD {cxx_standard})\n"
        "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n"
        "set(CMAKE_CXX_EXTENSIONS OFF)\n"
        "find_package(Nuski CONFIG REQUIRED COMPONENTS core NO_DEFAULT_PATH)\n"
        f"add_library(public_headers OBJECT\n  {src_list}\n)\n"
        "target_link_libraries(public_headers PRIVATE Nuski::core)\n"
        "if(MSVC)\n"
        "  target_compile_options(public_headers PRIVATE /W4 /utf-8 /permissive- /WX)\n"
        "else()\n"
        "  target_compile_options(public_headers PRIVATE -Wall -Wextra -Wpedantic -Werror)\n"
        "endif()\n"
    )
    (project_dir / "CMakeLists.txt").write_text(cmake_text, encoding="utf-8")
    return len(headers)


def verify_header_sweep(prefix_b: Path, work: Path, cmake_dir_b: Path, opts: dict) -> int:
    """Compile every installed header from moved prefix B with warnings as errors."""
    sweep_src = work / "header_sweep_src"
    sweep_build = work / "header_sweep_build"
    count = generate_header_sweep_project(prefix_b, sweep_src, str(opts["cxx_standard"]))
    cmake_configure_and_build(sweep_src, sweep_build, cmake_dir_b, opts, cwd=work)
    return count


def detect_cmake_executable_name(cmakelists: Path, default_name: str) -> str:
    """Detect the executable target name declared in a CMakeLists.txt file."""
    text = cmakelists.read_text(encoding="utf-8")
    match = re.search(r"\badd_executable\s*\(\s*([A-Za-z0-9_.-]+)", text)
    return match.group(1) if match else default_name


def verify_sdk_19mod(prefix_b: Path, work: Path, cmake_dir_b: Path, opts: dict) -> bool:
    """Build and execute share/nuski/examples/sdk_19mod against moved prefix B if present."""
    mod_dir = prefix_b / "share/nuski/examples/sdk_19mod"
    cmakelists = mod_dir / "CMakeLists.txt"
    if not cmakelists.is_file():
        return False
    mod_build = work / "sdk_19mod_build"
    cmake_configure_and_build(mod_dir, mod_build, cmake_dir_b, opts, cwd=work)
    exe_name = detect_cmake_executable_name(cmakelists, "sdk_19mod")
    exe = find_built_executable(mod_build, exe_name)
    run_checked([str(exe)], cwd=exe.parent, label=f"Run {exe.name}")
    return True


def verify_sdk_consumers(prefix_a: Path, work: Path, opts: dict) -> dict:
    """Run prefix A starter build, move-and-delete to prefix B, and verify moved B consumers."""
    starter_ok = verify_prefix_a_starter(prefix_a, work, opts)
    prefix_b = work / "nuski sdk moved B"
    shutil.move(str(prefix_a), str(prefix_b))
    if prefix_a.exists():
        raise VerificationError("Prefix A still exists after relocation move")
    cmake_dir_b = find_nuski_cmake_dir(prefix_b)
    return {
        "starterPrefixA": starter_ok,
        "relocatedToPrefixB": True,
        "dxApiWidget": verify_dx_api_tool(prefix_b, work),
        "settingsPrefixB": verify_settings_consumer(prefix_b, work, cmake_dir_b, opts),
        "headerSweepCount": verify_header_sweep(prefix_b, work, cmake_dir_b, opts),
        "sdk19ModPrefixB": verify_sdk_19mod(prefix_b, work, cmake_dir_b, opts),
    }


# ---------------------------------------------------------------------------
# Top-Level Archive Verification Pipeline & CLI
# ---------------------------------------------------------------------------

def detect_archive_kind(archive: Path, requested: str) -> str:
    """Resolve --kind auto|sdk|apps|source from archive name or ZIP contents."""
    if requested != "auto":
        return requested
    lower = archive.name.lower()
    if lower.endswith((".tar.gz", ".tgz")):
        return "source"
    with zipfile.ZipFile(archive, "r") as zf:
        names = set(zf.namelist())
    has_sdk = "nuski-sdk.json" in names
    has_apps = "nuski-apps.json" in names
    if has_sdk and has_apps:
        raise VerificationError("Ambiguous ZIP archive: contains both nuski-sdk.json and nuski-apps.json")
    if has_sdk:
        return "sdk"
    if has_apps:
        return "apps"
    raise VerificationError("Cannot auto-detect archive kind: missing nuski-sdk.json or nuski-apps.json")


def verify_zip_archive(archive: Path, kind: str, opts: dict) -> dict:
    """Inspect, extract, audit, and (for SDK) relocate-and-build a ZIP archive."""
    manifest_name = "nuski-sdk.json" if kind == "sdk" else "nuski-apps.json"
    with tempfile.TemporaryDirectory(prefix="nuski-verify-") as tmp:
        work = Path(tmp)
        prefix_a = work / "nuski sdk A"
        zip_modes = extract_zip_safe(archive, prefix_a)
        manifest = verify_manifest(prefix_a, manifest_name, zip_modes)
        verify_licenses(prefix_a, kind)
        scan_leaks(prefix_a)
        binary_imports = audit_binaries(prefix_a)
        if kind == "apps" and not binary_imports:
            raise VerificationError("Reference apps archive contains no binaries in bin/")
        demo_audits = {} if opts["skip_demos"] else audit_demo_binaries(prefix_a)
        consumers = None
        if kind == "sdk" and not opts["skip_build"]:
            consumers = verify_sdk_consumers(prefix_a, work, opts)
    return {
        "kind": kind,
        "manifestFileCount": len(manifest["files"]),
        "binaryImports": binary_imports,
        "demoAudits": demo_audits,
        "consumers": consumers,
    }


def verify_archive(args: argparse.Namespace) -> dict:
    """Run full verification according to parsed CLI arguments."""
    if args.jobs < 1:
        raise VerificationError("--jobs must be at least 1")
    archive = args.archive.resolve()
    sig_path = args.sig.resolve() if args.sig else archive.with_name(archive.name + ".sig")
    allowed = args.allowed_signers.resolve()
    sig_info = verify_sshsig_file(
        archive, sig_path, allowed,
        namespace=args.namespace,
        principal=args.principal,
        cross_check_ssh=args.cross_check_ssh,
    )
    checksums: dict = {}
    if args.sha256:
        checksums["sha256Sidecar"] = verify_sha256_sidecar(archive, args.sha256.resolve())
    if args.sums:
        sums_sig = args.sums_sig.resolve() if args.sums_sig else None
        checksums["sums"] = verify_sums_file(
            archive, args.sums.resolve(), allowed,
            namespace=args.namespace, sums_sig_path=sums_sig,
            cross_check_ssh=args.cross_check_ssh,
        )
    kind = detect_archive_kind(archive, args.kind)
    if kind == "source":
        body = {"kind": "source", "source": inspect_source_tar_safe(archive)}
    else:
        opts = {
            "skip_demos": args.skip_demos,
            "skip_build": args.skip_build,
            "compiler": args.compiler,
            "cxx_standard": args.cxx_standard,
            "jobs": args.jobs,
            "generator": args.generator,
        }
        body = verify_zip_archive(archive, kind, opts)
    return {"passed": True, "signature": sig_info, "checksums": checksums, **body}


def build_parser() -> argparse.ArgumentParser:
    """Construct the standalone CLI parser."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", required=True, type=Path, help="Release archive (.zip or .tar.gz)")
    parser.add_argument("--sig", type=Path, help="Detached SSHSIG file (default: <archive>.sig)")
    parser.add_argument("--allowed-signers", required=True, type=Path, help="Trusted allowed_signers file")
    parser.add_argument("--namespace", default=DEFAULT_NAMESPACE, help="Expected SSHSIG namespace")
    parser.add_argument("--principal", help="Optional required signer principal")
    parser.add_argument("--cross-check-ssh", action="store_true", help="Also verify via ssh-keygen -Y verify")
    parser.add_argument("--sha256", type=Path, help="Optional .sha256 sidecar file to verify")
    parser.add_argument("--sums", type=Path, help="Optional SHA256SUMS file (also verifies SHA256SUMS.sig)")
    parser.add_argument("--sums-sig", type=Path, help="Optional detached signature path for --sums")
    parser.add_argument("--kind", choices=("auto", "sdk", "apps", "source"), default="auto")
    parser.add_argument("--skip-demos", action="store_true", help="Skip bin/* --headless-audit execution")
    parser.add_argument("--skip-build", action="store_true", help="Skip SDK consumer CMake builds")
    parser.add_argument("--compiler", help="C++ compiler for SDK consumer builds (e.g. g++, clang++)")
    parser.add_argument("--cxx-standard", choices=("20", "23"), default="20")
    parser.add_argument("--jobs", type=int, default=2, help="Parallel build job cap (default: 2)")
    parser.add_argument("--generator", default="Ninja", help="CMake generator (default: Ninja)")
    parser.add_argument("--json", action="store_true", help="Print JSON verification report")
    return parser


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    args = build_parser().parse_args(argv)
    try:
        report = verify_archive(args)
    except (OSError, ValueError, zipfile.BadZipFile, tarfile.TarError,
            subprocess.SubprocessError, VerificationError) as exc:
        print(f"Verification failed: {exc}", file=sys.stderr)
        return 1
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        sig = report["signature"]
        print(f"Verified {sig['file']} ({report['kind']}) signed by {sig['principal']} [{sig['fingerprint']}]")
    return 0


if __name__ == "__main__":
    sys.exit(main())
