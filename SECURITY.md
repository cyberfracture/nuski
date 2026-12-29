# Security Policy

**Maintainer:** Cyber System Technologies LLC

> *Informational Policy Only:* This document describes how to report suspected vulnerabilities privately. It creates no contractual response-time guarantee, maintenance obligation, warranty, or SLA, and does not amend [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md). Numeric response targets apply solely under a mutually signed Enterprise Maintenance Schedule.

## Reporting a Vulnerability Privately

Please **do not** disclose suspected security vulnerabilities or crash proof-of-concepts with security impact in public GitHub issues, pull requests, or discussions.

Report suspected security issues privately to:
- **Email:** `security@cyberfracture.com`

Please include:
1. Affected Nuski version / git commit and target platform (Linux / Windows / macOS).
2. Minimal reproduction steps or proof-of-concept input (omit credentials, personal data, and confidential third-party material).
3. Brief impact assessment (e.g., memory corruption, crash, privilege boundary, or data-redaction bypass).

## Triage & Coordinated Disclosure

- Reports are triaged on a **best-effort basis** (we aim to acknowledge reports when reasonably practicable, without guaranteeing response or remediation timelines).
- We request coordinated disclosure until a fix can be validated under ASan + UBSan + LSan.
- Public reporter attribution in release notes is published **only with the reporter's affirmative written permission**.
- Applicable mandatory statutory reporting obligations and separately signed Enterprise maintenance agreements remain unaffected.

## Release Artifact Verification

Nuski signs release archives and `SHA256SUMS` offline with OpenSSH SSHSIG v1 and Ed25519. The signer is `release@cyberfracture.com` in the `nuski-release` namespace. The pinned key has SHA-256 fingerprint `SHA256:1dNT0RAjkCrc+lZjvXlfRU5h43y/uO8wxYe2g58Td6I`.

Obtain [verify_sdk.py](scripts/verify_sdk.py) and [allowed_signers](release/allowed_signers) from a trusted copy of the project independently of the archive under test. Check that the entire `allowed_signers` file contains only this entry.

```text
release@cyberfracture.com namespaces="nuski-release" ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAnX6i9prbNxlWWsPr8saiOI3DeGfscQwUR3ZhTG4Hyo
```

Keep the archive, its detached `.sig`, `SHA256SUMS` and `SHA256SUMS.sig` together with those two trusted files. Preserve the published filenames. Stop if any check fails.

### Standalone verification on Linux, macOS and Windows

Replace both occurrences of `<zip>` with the SDK filename before running this command offline.

```sh
python3 verify_sdk.py --archive <zip> --sig <zip>.sig --allowed-signers allowed_signers --sums SHA256SUMS
```

The RFC 8032 Ed25519 verifier uses only the Python 3 standard library and has zero external dependencies. It checks both signatures and matches the archive digest to the signed manifest before extraction. The default SDK run also inspects binaries, runs headless demos and builds relocated consumers, which requires platform tools, CMake, Ninja and a compatible C++ compiler. See [distribution testing](docs/testing.md#release-artifact-checks).

**Windows users should use `verify_sdk.py` without `--cross-check-ssh`.** Win32-OpenSSH `ssh-keygen -Y verify` hangs on large stdin inputs over 64 KiB.

### POSIX verification with OpenSSH

Set `zip` to the published filename. Verify both signatures over the original bytes. Compare the printed SHA-256 digest with the entry for that exact filename in the authenticated `SHA256SUMS`.

```sh
zip='nuski-0.8.0-linux-x86_64-gnu-13.2.0-release.zip'
ssh-keygen -Y verify -f allowed_signers -I release@cyberfracture.com -n nuski-release -s "$zip.sig" < "$zip" &&
ssh-keygen -Y verify -f allowed_signers -I release@cyberfracture.com -n nuski-release -s SHA256SUMS.sig < SHA256SUMS &&
shasum -a 256 "$zip"
```

On systems with GNU coreutils, `sha256sum "$zip"` also prints the digest. These OpenSSH checks can be performed without running any programs from the archive.

## Supported Releases

| Release Line | Security Triage Status |
| --- | --- |
| Latest `1.x` release, starting at `1.0.0` GA | Best-effort triage |
| `0.9.0` RC | Best-effort triage during the freeze leading to GA |
| Older `0.x` tags | Unmaintained (upgrade to latest) |
| Enterprise LTS branches (`1.x+`) | Per separately signed Enterprise Maintenance Schedule |
