# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Unit tests for OpenSSH SSHSIG Ed25519 signing and standalone SDK verification."""

from __future__ import annotations

import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock
import warnings
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import sign_sdk  # noqa: E402
import verify_sdk  # noqa: E402

# Official RFC 8032 Section 7.1 Ed25519 test vectors.
RFC8032_VECTORS = (
    (
        "TEST 1 (empty)",
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
        "",
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
        "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
    ),
    (
        "TEST 2 (1 byte)",
        "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
        "72",
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
        "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
    ),
    (
        "TEST 3 (2 bytes)",
        "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
        "af82",
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
        "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
    ),
    (
        "TEST SHA(abc)",
        "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
        "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
        "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b589"
        "09351fc9ac90b3ecfdfbc7c66431e0303dca179c138ac17ad9bef1177331a704",
    ),
)

RELEASE_SIGNER_LINE = (
    'release@cyberfracture.com namespaces="nuski-release" ssh-ed25519 '
    "AAAAC3NzaC1lZDI1NTE5AAAAIAnX6i9prbNxlWWsPr8saiOI3DeGfscQwUR3ZhTG4Hyo"
)
RELEASE_SIGNER_FINGERPRINT = "SHA256:1dNT0RAjkCrc+lZjvXlfRU5h43y/uO8wxYe2g58Td6I"


def flip_bit(data: bytes, index: int, mask: int = 1) -> bytes:
    """Return a copy of data with one byte XORed by mask."""
    buf = bytearray(data)
    buf[index] ^= mask
    return bytes(buf)


def generate_ephemeral_keypair(directory: Path, name: str = "ephemeral") -> tuple[Path, str]:
    """Generate an unencrypted ephemeral Ed25519 keypair via ssh-keygen."""
    key_path = directory / name
    subprocess.run(
        ["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", f"{name}@example.com", "-f", str(key_path)],
        check=True,
    )
    pub_tokens = (directory / f"{name}.pub").read_text(encoding="utf-8").strip().split()
    return key_path, f"{pub_tokens[0]} {pub_tokens[1]}"


def write_allowed_signers(
    path: Path,
    principal: str,
    pub_spec: str,
    options: str = 'namespaces="nuski-release"',
) -> Path:
    """Write a single-line OpenSSH allowed_signers file."""
    parts = [principal, options, pub_spec] if options else [principal, pub_spec]
    path.write_text(" ".join(parts) + "\n", encoding="utf-8")
    return path


def build_minimal_pe64(dll_names: list[str]) -> bytes:
    """Construct a valid minimal PE32+ binary whose import table lists dll_names."""
    pe_off = 0x80
    opt_off = pe_off + 24
    opt_size = 240
    sec_off = opt_off + opt_size
    sec_rva = 0x1000
    sec_raw = 0x200
    desc_bytes = bytearray()
    names_bytes = bytearray()
    name_rva_base = sec_rva + (len(dll_names) + 1) * 20
    for dll in dll_names:
        desc_bytes.extend(struct.pack("<IIIII", 0, 0, 0, name_rva_base + len(names_bytes), 0))
        names_bytes.extend(dll.encode("ascii") + b"\x00")
    desc_bytes.extend(b"\x00" * 20)
    section_data = bytes(desc_bytes + names_bytes)
    buf = bytearray(sec_raw + len(section_data))
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 0x3C, pe_off)
    buf[pe_off:pe_off + 4] = b"PE\x00\x00"
    struct.pack_into("<H", buf, pe_off + 6, 1)
    struct.pack_into("<H", buf, pe_off + 20, opt_size)
    struct.pack_into("<H", buf, opt_off, 0x20B)
    struct.pack_into("<I", buf, opt_off + 108, 16)
    struct.pack_into("<II", buf, opt_off + 120, sec_rva, len(desc_bytes))
    buf[sec_off:sec_off + 8] = b".idata\x00\x00"
    struct.pack_into("<IIII", buf, sec_off + 8, len(section_data), sec_rva, len(section_data), sec_raw)
    buf[sec_raw:sec_raw + len(section_data)] = section_data
    return bytes(buf)


def base_sdk_files(kind: str = "sdk") -> dict[str, tuple[bytes, int]]:
    """Build a minimal clean file map (path -> (content, unix_mode)) for SDK or apps."""
    files: dict[str, tuple[bytes, int]] = {}
    notices = list(verify_sdk.COMMON_REQUIRED_NOTICES)
    if kind == "sdk":
        notices.extend(verify_sdk.SDK_EXTRA_NOTICES)
    for rel in notices:
        files[f"share/licenses/Nuski/{rel}"] = (f"Notice: {rel}\n".encode("utf-8"), 0o100644)
    pe_bytes = build_minimal_pe64(["KERNEL32.dll", "ucrtbase.dll", "api-ms-win-crt-runtime-l1-1-0.dll"])
    files["bin/demo.exe"] = (pe_bytes, 0o100755)
    if kind == "sdk":
        files["lib/cmake/Nuski/NuskiConfig.cmake"] = (b"# relocatable config\n", 0o100644)
        files["include/nuski/core/version.h"] = (b"#pragma once\n", 0o100644)
    else:
        files["README.txt"] = (b"Nuski reference applications\n", 0o100644)
    return files


def build_manifest(files: dict[str, tuple[bytes, int]], kind: str = "sdk") -> dict:
    """Build a valid schema v1 nuski-sdk.json or nuski-apps.json manifest."""
    entries = []
    for rel in sorted(files):
        data, mode = files[rel]
        entries.append({
            "path": rel,
            "bytes": len(data),
            "mode": f"{mode & 0o777:04o}",
            "sha256": hashlib.sha256(data).hexdigest(),
        })
    return {"schemaVersion": 1, "version": "0.8.0", "kind": kind, "files": entries}


def write_zip_entries(zip_path: Path, raw_entries: list[tuple[str, bytes, int]]) -> Path:
    """Write explicit (arcname, data, unix_mode) entries to a deterministic ZIP."""
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", UserWarning)
        with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
            for arcname, data, unix_mode in raw_entries:
                info = zipfile.ZipInfo(arcname, date_time=(1980, 1, 1, 0, 0, 0))
                info.create_system = 3
                info.external_attr = unix_mode << 16
                info.compress_type = zipfile.ZIP_DEFLATED
                zf.writestr(info, data)
    return zip_path


def write_valid_archive(
    zip_path: Path,
    kind: str = "sdk",
    extra_files: dict[str, tuple[bytes, int]] | None = None,
    manifest_mutator=None,
) -> Path:
    """Create a valid (or deliberately mutated) SDK or apps ZIP archive."""
    files = base_sdk_files(kind)
    if extra_files:
        files.update(extra_files)
    manifest_name = "nuski-sdk.json" if kind == "sdk" else "nuski-apps.json"
    manifest = build_manifest(files, kind=kind)
    if manifest_mutator is not None:
        manifest_mutator(manifest, files)
    entries = [(rel, data, mode) for rel, (data, mode) in sorted(files.items())]
    manifest_bytes = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")
    entries.append((manifest_name, manifest_bytes, 0o100644))
    return write_zip_entries(zip_path, entries)


def write_source_tarball(tar_path: Path, top_dir: str = "nuski-0.8.0") -> Path:
    """Create a clean deterministic .tar.gz source archive."""
    with tarfile.open(tar_path, "w:gz") as tf:
        for rel in verify_sdk.SOURCE_REQUIRED_NOTICES:
            data = f"Source notice {rel}\n".encode("utf-8")
            info = tarfile.TarInfo(f"{top_dir}/{rel}")
            info.size = len(data)
            info.mode = 0o644
            tf.addfile(info, io.BytesIO(data))
    return tar_path


class TestRfc8032Ed25519(unittest.TestCase):
    """RFC 8032 official test vectors and canonical/malleability edge cases."""

    def test_official_vectors_pass(self) -> None:
        for label, pk_hex, msg_hex, sig_hex in RFC8032_VECTORS:
            with self.subTest(vector=label):
                self.assertTrue(verify_sdk.ed25519_verify(
                    bytes.fromhex(pk_hex), bytes.fromhex(msg_hex), bytes.fromhex(sig_hex)
                ))

    def test_mutated_r_s_pubkey_and_message_rejected(self) -> None:
        _, pk_hex, msg_hex, sig_hex = RFC8032_VECTORS[1]
        pk, msg, sig = bytes.fromhex(pk_hex), bytes.fromhex(msg_hex), bytes.fromhex(sig_hex)
        self.assertFalse(verify_sdk.ed25519_verify(pk, flip_bit(msg, 0), sig))
        self.assertFalse(verify_sdk.ed25519_verify(pk, msg, flip_bit(sig, 0)))
        self.assertFalse(verify_sdk.ed25519_verify(pk, msg, flip_bit(sig, 32)))
        self.assertFalse(verify_sdk.ed25519_verify(flip_bit(pk, 0), msg, sig))
        self.assertFalse(verify_sdk.ed25519_verify(pk[:-1], msg, sig))
        self.assertFalse(verify_sdk.ed25519_verify(pk, msg, sig[:-1]))

    def test_non_canonical_s_and_y_and_neg_zero_rejected(self) -> None:
        _, pk_hex, msg_hex, sig_hex = RFC8032_VECTORS[0]
        pk, msg, sig = bytes.fromhex(pk_hex), bytes.fromhex(msg_hex), bytes.fromhex(sig_hex)
        s_noncanonical = int.from_bytes(sig[32:], "little") + verify_sdk.ED25519_L
        malleable_sig = sig[:32] + s_noncanonical.to_bytes(32, "little")
        self.assertFalse(verify_sdk.ed25519_verify(pk, msg, malleable_sig))

        noncanonical_y = verify_sdk.ED25519_P.to_bytes(32, "little")
        self.assertIsNone(verify_sdk.ed_decode_point(noncanonical_y))
        self.assertFalse(verify_sdk.ed25519_verify(noncanonical_y, msg, sig))
        self.assertFalse(verify_sdk.ed25519_verify(pk, msg, noncanonical_y + sig[32:]))

        neg_zero_point = ((1 << 255) | 1).to_bytes(32, "little")
        self.assertIsNone(verify_sdk.ed_decode_point(neg_zero_point))

    def test_group_order_and_cofactor_clearing(self) -> None:
        self.assertTrue(verify_sdk.ed_equal(
            verify_sdk.ed_mul(verify_sdk.ED25519_BASE, verify_sdk.ED25519_L),
            verify_sdk.ED25519_IDENTITY,
        ))
        order2_point = (0, verify_sdk.ED25519_P - 1, 1, 0)
        self.assertTrue(verify_sdk.ed_equal(
            verify_sdk.ed_mul8(order2_point),
            verify_sdk.ED25519_IDENTITY,
        ))

    def test_small_order_public_keys_rejected(self) -> None:
        small_order_keys = (
            b"\x00" * 32,
            b"\x01" + b"\x00" * 31,
            (verify_sdk.ED25519_P - 1).to_bytes(32, "little"),
        )
        zero_sig = b"\x00" * 64
        for raw_pk in small_order_keys:
            with self.subTest(pubkey=raw_pk.hex()):
                self.assertFalse(verify_sdk.ed25519_verify(raw_pk, b"any message", zero_sig))
                ssh_blob = (
                    verify_sdk.ssh_pack_string(b"ssh-ed25519")
                    + verify_sdk.ssh_pack_string(raw_pk)
                )
                with self.assertRaisesRegex(verify_sdk.VerificationError, "small-order"):
                    verify_sdk.parse_ssh_ed25519_pubkey(ssh_blob)


@unittest.skipUnless(shutil.which("ssh-keygen"), "ssh-keygen is required for live SSHSIG tests")
class TestSshsigSignAndVerify(unittest.TestCase):
    """Live ssh-keygen ephemeral Ed25519 signing and pure-Python + cross-check verification."""

    def test_roundtrip_sign_and_verify_pure_and_cross_check(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            key, pub = generate_ephemeral_keypair(work, "release")
            signers = write_allowed_signers(work / "allowed_signers", "release@example.com", pub)
            artifact = work / "artifact.bin"
            artifact.write_bytes(b"nuski release payload v0.8.0\n")

            rc = sign_sdk.main([
                "--key", str(key),
                "--verify-with", str(signers),
                "--cross-check-ssh",
                str(artifact),
            ])
            self.assertEqual(rc, 0)
            sig = work / "artifact.bin.sig"
            self.assertTrue(sig.is_file())

            res_pure = verify_sdk.verify_sshsig_file(artifact, sig, signers, cross_check_ssh=False)
            self.assertFalse(res_pure["sshKeygenCrossChecked"])
            self.assertEqual(res_pure["principal"], "release@example.com")

            res_ssh = verify_sdk.verify_sshsig_file(artifact, sig, signers, cross_check_ssh=True)
            self.assertTrue(res_ssh["sshKeygenCrossChecked"])

            # Re-signing over an existing .sig must overwrite cleanly without prompting.
            artifact.write_bytes(b"updated payload v0.8.0\n")
            self.assertEqual(sign_sdk.main(["--key", str(key), "--verify-with", str(signers), str(artifact)]), 0)

    def test_namespace_mismatch_foreign_key_and_flipped_byte(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            key_a, pub_a = generate_ephemeral_keypair(work, "key_a")
            key_b, _ = generate_ephemeral_keypair(work, "key_b")
            signers_a = write_allowed_signers(work / "signers_a", "rel@example.com", pub_a)
            artifact = work / "pkg.zip"
            artifact.write_bytes(b"deterministic archive content")

            # Wrong namespace in signature
            sign_sdk.sign_file(key_a, artifact, namespace="wrong-ns")
            with self.assertRaisesRegex(verify_sdk.VerificationError, "namespace mismatch"):
                verify_sdk.verify_sshsig_file(artifact, work / "pkg.zip.sig", signers_a)

            # Namespace disallowed by allowed_signers option
            sign_sdk.sign_file(key_a, artifact, namespace="nuski-release")
            wrong_opt = write_allowed_signers(
                work / "signers_other_ns", "rel@example.com", pub_a, options='namespaces="other-ns"'
            )
            with self.assertRaisesRegex(verify_sdk.VerificationError, "not authorized"):
                verify_sdk.verify_sshsig_file(artifact, work / "pkg.zip.sig", wrong_opt)

            negated_opt = write_allowed_signers(
                work / "signers_neg_ns", "rel@example.com", pub_a, options='namespaces="*,!nuski-release"'
            )
            with self.assertRaisesRegex(verify_sdk.VerificationError, "not authorized"):
                verify_sdk.verify_sshsig_file(artifact, work / "pkg.zip.sig", negated_opt)

            # Foreign signing key rejected
            sign_sdk.sign_file(key_b, artifact, namespace="nuski-release")
            with self.assertRaisesRegex(verify_sdk.VerificationError, "not authorized"):
                verify_sdk.verify_sshsig_file(artifact, work / "pkg.zip.sig", signers_a)

            # Flipped byte in archive rejected
            sign_sdk.sign_file(key_a, artifact, namespace="nuski-release")
            artifact.write_bytes(flip_bit(artifact.read_bytes(), 5))
            with self.assertRaisesRegex(verify_sdk.VerificationError, "Invalid Ed25519 signature"):
                verify_sdk.verify_sshsig_file(artifact, work / "pkg.zip.sig", signers_a)

    def test_write_sums_and_verify_sums_tampering(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            key, pub = generate_ephemeral_keypair(work, "sums")
            signers = write_allowed_signers(work / "allowed_signers", "rel@example.com", pub)
            art_b = work / "b-file.zip"
            art_a = work / "a-file.zip"
            art_b.write_bytes(b"payload B")
            art_a.write_bytes(b"payload A")
            sums = work / "SHA256SUMS"

            rc = sign_sdk.main([
                "--key", str(key),
                "--write-sums", str(sums),
                "--verify-with", str(signers),
                "--cross-check-ssh",
                str(art_b), str(art_a),
            ])
            self.assertEqual(rc, 0)
            lines = sums.read_text(encoding="utf-8").splitlines()
            self.assertEqual([line.split()[1] for line in lines], ["a-file.zip", "b-file.zip"])
            self.assertTrue((work / "SHA256SUMS.sig").is_file())

            # Tampering SHA256SUMS fails signature check.
            sums.write_text(sums.read_text(encoding="utf-8") + " ", encoding="utf-8")
            with self.assertRaisesRegex(verify_sdk.VerificationError, "Invalid Ed25519 signature"):
                verify_sdk.verify_sums_file(art_a, sums, signers)

    def test_allowed_signers_trust_anchor_and_options(self) -> None:
        parsed = verify_sdk.parse_allowed_signers(f"# comment\n\n{RELEASE_SIGNER_LINE}\n")
        self.assertEqual(len(parsed), 1)
        self.assertEqual(parsed[0]["principals"], ["release@cyberfracture.com"])
        self.assertEqual(parsed[0]["fingerprint"], RELEASE_SIGNER_FINGERPRINT)
        self.assertTrue(verify_sdk.namespace_allowed(parsed[0]["options"]["namespaces"], "nuski-release"))
        self.assertFalse(verify_sdk.namespace_allowed(parsed[0]["options"]["namespaces"], "other"))

        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            key, pub = generate_ephemeral_keypair(work, "opt")
            artifact = work / "item.bin"
            artifact.write_bytes(b"hello")
            sign_sdk.sign_file(key, artifact)

            no_opts = write_allowed_signers(work / "no_opts", "rel@example.com", pub, options="")
            verify_sdk.verify_sshsig_file(artifact, work / "item.bin.sig", no_opts)

            expired = write_allowed_signers(
                work / "expired", "rel@example.com", pub,
                options='namespaces="nuski-release",valid-before="20200101Z"',
            )
            with self.assertRaisesRegex(verify_sdk.VerificationError, "not authorized"):
                verify_sdk.verify_sshsig_file(artifact, work / "item.bin.sig", expired)

            cert_auth = write_allowed_signers(
                work / "ca", "rel@example.com", pub,
                options='cert-authority,namespaces="nuski-release"',
            )
            with self.assertRaisesRegex(verify_sdk.VerificationError, "not authorized"):
                verify_sdk.verify_sshsig_file(artifact, work / "item.bin.sig", cert_auth)


@unittest.skipUnless(shutil.which("ssh-keygen"), "ssh-keygen is required for signed archive tests")
class TestArchiveVerificationAndTampering(unittest.TestCase):
    """End-to-end zero-checkout archive, ZIP safety, leak, manifest, and binary checks."""

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.work = Path(self._tmp.name)
        self.key, pub = generate_ephemeral_keypair(self.work, "arch")
        self.signers = write_allowed_signers(self.work / "allowed_signers", "rel@example.com", pub)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def sign_and_verify_cli(self, archive: Path, extra_args: list[str] | None = None) -> int:
        sign_sdk.sign_file(self.key, archive)
        argv = [
            "--archive", str(archive),
            "--allowed-signers", str(self.signers),
            "--skip-demos",
            "--skip-build",
            *(extra_args or []),
        ]
        return verify_sdk.main(argv)

    def test_valid_sdk_apps_source_and_standalone_isolation(self) -> None:
        sdk_zip = write_valid_archive(self.work / "nuski-0.8.0-sdk.zip", kind="sdk")
        apps_zip = write_valid_archive(self.work / "nuski-apps-0.8.0.zip", kind="apps")
        src_tar = write_source_tarball(self.work / "nuski-0.8.0-src.tar.gz")
        sums = self.work / "SHA256SUMS"
        self.assertEqual(
            sign_sdk.main([
                "--key", str(self.key), "--write-sums", str(sums),
                str(sdk_zip), str(apps_zip), str(src_tar),
            ]),
            0,
        )
        sidecar = self.work / "nuski-0.8.0-sdk.zip.sha256"
        sidecar.write_text(f"{verify_sdk.sha256_file(sdk_zip)}  {sdk_zip.name}\n", encoding="utf-8")

        # Run standalone copy of verify_sdk.py from an isolated directory with empty PYTHONPATH.
        iso = self.work / "isolated"
        iso.mkdir()
        standalone = iso / "verify_sdk.py"
        shutil.copyfile(ROOT / "scripts/verify_sdk.py", standalone)
        env = dict(os.environ, PYTHONPATH="")
        for archive, extra in (
            (sdk_zip, ["--sha256", str(sidecar), "--sums", str(sums), "--cross-check-ssh", "--json"]),
            (apps_zip, ["--sums", str(sums), "--json"]),
            (src_tar, ["--sums", str(sums), "--json"]),
        ):
            proc = subprocess.run(
                [
                    sys.executable, str(standalone),
                    "--archive", str(archive),
                    "--allowed-signers", str(self.signers),
                    "--skip-demos", "--skip-build",
                    *extra,
                ],
                cwd=iso, env=env, capture_output=True, text=True, check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)
            payload = json.loads(proc.stdout)
            self.assertTrue(payload["passed"])

    def test_zip_slip_absolute_backslash_symlink_and_collisions_rejected(self) -> None:
        bad_cases = [
            ("traversal", [("../escape.txt", b"x", 0o100644)]),
            ("absolute", [("/etc/passwd", b"x", 0o100644)]),
            ("drive", [("C:/evil.txt", b"x", 0o100644)]),
            ("backslash", [("a\\..\\evil.txt", b"x", 0o100644)]),
            ("symlink", [("link.txt", b"/etc/passwd", 0o120777)]),
            ("duplicate", [("a.txt", b"1", 0o100644), ("a.txt", b"2", 0o100644)]),
            ("case_file", [("Share/A.txt", b"1", 0o100644), ("Share/a.txt", b"2", 0o100644)]),
            ("case_dir", [("Share/a.txt", b"1", 0o100644), ("share/b.txt", b"2", 0o100644)]),
            ("ofl_fixture", [("share/licenses/Nuski/LICENSES/OFL-1.1.txt", b"ofl", 0o100644)]),
            ("test_font", [("share/nuski/test_sans.ttf", b"ttf", 0o100644)]),
        ]
        for label, entries in bad_cases:
            with self.subTest(case=label):
                bad_zip = write_zip_entries(self.work / f"bad_{label}.zip", entries)
                with self.assertRaises(verify_sdk.VerificationError):
                    verify_sdk.inspect_zip_safe(bad_zip)

    def test_leak_scan_rejects_host_paths_and_sibling_token(self) -> None:
        leaks = [
            ("home_path", ("/" + "home" + "/builder/nuski").encode("utf-8")),
            ("users_path", ("/" + "Users" + "/builder/nuski").encode("utf-8")),
            ("sibling_tok", ("repo " + "link" + "ula ref").encode("utf-8")),
        ]
        for label, content in leaks:
            with self.subTest(leak=label):
                zpath = write_valid_archive(
                    self.work / f"leak_{label}.zip",
                    extra_files={"lib/cmake/Nuski/NuskiTargets.cmake": (content, 0o100644)},
                )
                self.assertEqual(self.sign_and_verify_cli(zpath), 1)

    def test_manifest_tampering_missing_extra_modified_and_mode_rejected(self) -> None:
        # Missing file listed in manifest
        def add_ghost(manifest, _files):
            manifest["files"].append({
                "path": "include/nuski/ghost.h",
                "bytes": 4,
                "mode": "0644",
                "sha256": hashlib.sha256(b"test").hexdigest(),
            })

        z_missing = write_valid_archive(self.work / "missing.zip", manifest_mutator=add_ghost)
        self.assertEqual(self.sign_and_verify_cli(z_missing), 1)

        # Extra unlisted file present in ZIP
        def drop_one(manifest, _files):
            manifest["files"] = [e for e in manifest["files"] if e["path"] != "include/nuski/core/version.h"]

        z_extra = write_valid_archive(self.work / "extra.zip", manifest_mutator=drop_one)
        self.assertEqual(self.sign_and_verify_cli(z_extra), 1)

        # Same-size modified file (sha256 mismatch)
        def corrupt_file(_manifest, files):
            files["include/nuski/core/version.h"] = (b"#pragma once!", 0o100644)

        z_mod = write_valid_archive(self.work / "modified.zip", manifest_mutator=corrupt_file)
        self.assertEqual(self.sign_and_verify_cli(z_mod), 1)

        # Binary lacking executable bit in ZIP
        def strip_exec(manifest, files):
            data, _ = files["bin/demo.exe"]
            files["bin/demo.exe"] = (data, 0o100644)
            for item in manifest["files"]:
                if item["path"] == "bin/demo.exe":
                    item["mode"] = "0644"

        z_noexec = write_valid_archive(self.work / "noexec.zip", manifest_mutator=strip_exec)
        self.assertEqual(self.sign_and_verify_cli(z_noexec), 1)

        # Missing required SDK license notice (MIT-0.txt)
        def drop_mit0(manifest, files):
            target = "share/licenses/Nuski/LICENSES/MIT-0.txt"
            del files[target]
            manifest["files"] = [e for e in manifest["files"] if e["path"] != target]

        z_nolic = write_valid_archive(self.work / "nolic.zip", manifest_mutator=drop_mit0)
        self.assertEqual(self.sign_and_verify_cli(z_nolic), 1)

    def test_binary_import_audits_pe_elf_and_macos(self) -> None:
        good_pe = self.work / "good.exe"
        good_pe.write_bytes(build_minimal_pe64([
            "KERNEL32.dll",
            "combase.dll",
            "vcruntime140.dll",
            "vcruntime140_threads.dll",
            "msvcp140_codecvt_ids.dll",
            "api-ms-win-core-heap-l1-1-0.dll",
        ]))
        imports = verify_sdk.audit_pe_binary(good_pe)
        self.assertIn("kernel32.dll", imports)
        self.assertIn("combase.dll", imports)
        self.assertIn("vcruntime140_threads.dll", imports)
        self.assertIn("msvcp140_codecvt_ids.dll", imports)

        bad_pe = self.work / "bad_dep.exe"
        bad_pe.write_bytes(build_minimal_pe64(["KERNEL32.dll", "libfreetype-6.dll"]))
        with self.assertRaisesRegex(verify_sdk.VerificationError, "Unapproved Windows DLL"):
            verify_sdk.audit_pe_binary(bad_pe)

        dbg_pe = self.work / "bad_crt.exe"
        dbg_pe.write_bytes(build_minimal_pe64(["KERNEL32.dll", "vcruntime140d.dll"]))
        with self.assertRaisesRegex(verify_sdk.VerificationError, "Unapproved Windows DLL"):
            verify_sdk.audit_pe_binary(dbg_pe)

        elf_stub = self.work / "demo_elf"
        elf_stub.write_bytes(b"\x7fELF" + b"\x00" * 60)
        ok_out = " 0x00000001 (NEEDED) Shared library: [libc.so.6]\n 0x00000001 (NEEDED) Shared library: [libstdc++.so.6]\n"
        bad_out = ok_out + " 0x00000001 (NEEDED) Shared library: [libfreetype.so.6]\n"
        rpath_out = ok_out + " 0x0000001d (RUNPATH) Library runpath: [/" + "home" + "/dev/build]\n"
        with mock.patch("shutil.which", return_value="/usr/bin/readelf"):
            with mock.patch("subprocess.run", return_value=mock.Mock(returncode=0, stdout=ok_out, stderr="")):
                self.assertEqual(verify_sdk.audit_elf_binary(elf_stub), ["libc.so.6", "libstdc++.so.6"])
            with mock.patch("subprocess.run", return_value=mock.Mock(returncode=0, stdout=bad_out, stderr="")):
                with self.assertRaisesRegex(verify_sdk.VerificationError, "Unapproved DT_NEEDED"):
                    verify_sdk.audit_elf_binary(elf_stub)
            with mock.patch("subprocess.run", return_value=mock.Mock(returncode=0, stdout=rpath_out, stderr="")):
                with self.assertRaisesRegex(verify_sdk.VerificationError, "Disallowed ELF RPATH/RUNPATH"):
                    verify_sdk.audit_elf_binary(elf_stub)

        self.assertTrue(verify_sdk.validate_macos_dep("/usr/lib/libobjc.A.dylib"))
        self.assertTrue(verify_sdk.validate_macos_dep("/System/Library/Frameworks/Metal.framework/Versions/A/Metal"))
        self.assertFalse(verify_sdk.validate_macos_dep("/opt/homebrew/lib/libharfbuzz.0.dylib"))

    def test_headless_audit_json_enforcement(self) -> None:
        fake_bin = self.work / "fake_demo"
        fake_bin.write_bytes(b"")
        ok_proc = mock.Mock(returncode=0, stdout='{"passed": true, "violations": []}', stderr="")
        with mock.patch("subprocess.run", return_value=ok_proc):
            self.assertTrue(verify_sdk.run_headless_audit(fake_bin)["passed"])
        bad_proc = mock.Mock(returncode=0, stdout='{"passed": true, "violations": [{"id": "v1"}]}', stderr="")
        with mock.patch("subprocess.run", return_value=bad_proc):
            with self.assertRaisesRegex(verify_sdk.VerificationError, "headless audit failed"):
                verify_sdk.run_headless_audit(fake_bin)

    def test_sdk_relocation_move_and_delete_consumer_flow(self) -> None:
        prefix_a = self.work / "nuski sdk A"
        share = prefix_a / "share/nuski"
        for rel in ("scripts/nuski_scaffold.py", "scripts/nuski_api.py", "docs/nuski_api_spec.json"):
            dest = share / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / rel, dest)
        shutil.copytree(ROOT / "examples/minimal_starter", share / "examples/minimal_starter")
        (prefix_a / "lib/cmake/Nuski").mkdir(parents=True)
        (prefix_a / "lib/cmake/Nuski/NuskiConfig.cmake").write_text("# mock\n", encoding="utf-8")
        (prefix_a / "include/nuski/core").mkdir(parents=True)
        (prefix_a / "include/nuski/core/sample.h").write_text("#pragma once\n", encoding="utf-8")
        (share / "examples/settings").mkdir(parents=True)
        (share / "examples/settings/CMakeLists.txt").write_text("add_executable(nuski_settings main.cpp)\n", encoding="utf-8")
        (share / "examples/sdk_19mod").mkdir(parents=True)
        (share / "examples/sdk_19mod/CMakeLists.txt").write_text("add_executable(nuski_sdk_19mod main.cpp)\n", encoding="utf-8")

        recorded: list[tuple[str, str, bool]] = []

        def fake_cmake(source: Path, build: Path, cmake_dir: Path, _opts: dict, cwd: Path) -> None:
            recorded.append((source.name, cmake_dir.as_posix(), prefix_a.exists()))
            build.mkdir(parents=True, exist_ok=True)
            suffix = ".exe" if sys.platform == "win32" else ""
            for exe_name in ("nuski_starter_check", "nuski_settings", "nuski_sdk_19mod"):
                (build / f"{exe_name}{suffix}").write_bytes(b"")

        real_run_checked = verify_sdk.run_checked

        def fake_run_checked(cmd: list[str], cwd: Path, label: str):
            if label.startswith("Run "):
                return mock.Mock(returncode=0, stdout="", stderr="")
            return real_run_checked(cmd, cwd, label)

        opts = {"generator": "Ninja", "cxx_standard": "23", "jobs": 2, "compiler": None}
        with mock.patch.object(verify_sdk, "cmake_configure_and_build", side_effect=fake_cmake), \
             mock.patch.object(verify_sdk, "run_headless_audit", return_value={"passed": True, "violations": []}), \
             mock.patch.object(verify_sdk, "run_checked", side_effect=fake_run_checked):
            res = verify_sdk.verify_sdk_consumers(prefix_a, self.work, opts)

        self.assertFalse(prefix_a.exists())
        self.assertTrue((self.work / "nuski sdk moved B").is_dir())
        self.assertTrue(res["starterPrefixA"])
        self.assertTrue(res["relocatedToPrefixB"])
        self.assertTrue(res["dxApiWidget"])
        self.assertTrue(res["settingsPrefixB"])
        self.assertEqual(res["headerSweepCount"], 1)
        self.assertTrue(res["sdk19ModPrefixB"])
        self.assertEqual(len(recorded), 4)
        self.assertIn("nuski sdk A", recorded[0][1])
        self.assertTrue(recorded[0][2])
        for _src, cdir, a_exists in recorded[1:]:
            self.assertIn("nuski sdk moved B", cdir)
            self.assertFalse(a_exists)
        sweep_cmake = (self.work / "header_sweep_src/CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("CMAKE_CXX_STANDARD 23", sweep_cmake)
        self.assertIn("-Wall -Wextra -Wpedantic -Werror", sweep_cmake)
        self.assertIn("/W4 /utf-8 /permissive- /WX", sweep_cmake)


if __name__ == "__main__":
    unittest.main()
