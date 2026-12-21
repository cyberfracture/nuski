# Contributing to Nuski

External contributions — bug fixes, platform improvements (Wayland, XCB, Win32, Cocoa, Vulkan, Metal, D3D12), widgets, accessibility enhancements, benchmarks, tests, and documentation — are **welcome and appreciated**.

Because Nuski is **dual-licensed** under **GPLv3 (`GPL-3.0-only`)** and the **Nuski Commercial License** ([COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md)), every merged pull request must follow the contributor rights and engineering quality standards below.

---

## 1. Contributor License Agreements (ICLA & CCLA)

To keep Nuski lawfully dual-licensed, **all external contributors (including every `Co-authored-by:` author) must execute our Contributor License Agreement before merge**:

- **Individual author (always required):** [ICLA v1.0](CLA.md) — signed electronically by commenting `I have read Nuski ICLA v1.0 and I hereby sign the CLA` on the pull request.
- **Employer / entity-owned contributions (additionally required):** Whenever a contribution is created in the scope of employment, under contract, or owned by an employer, university, or client, **BOTH** the individual author's `ICLA v1.0` **AND** the owning entity's countersigned [CCLA v1.0](CORPORATE-CLA.md) (listing the author on Schedule A) are required before merge.

### Key Contributor Protections
- **You keep copyright ownership.** `ICLA v1.0` and `CCLA v1.0` are copyright and patent license grants to Cyber System Technologies LLC — not copyright assignments — with Apache-style defensive patent termination.
- **Open-Framework Publication Covenant:** Under Section 5 of [CLA.md](CLA.md) and [CORPORATE-CLA.md](CORPORATE-CLA.md), accepted contributions included in any generally available framework release are published in source form under `GPL-3.0-only` (or a GPLv3-compatible OSI-approved license) within 90 days of general release.
- **Why DCO alone isn't enough:** A `Signed-off-by` line certifies inbound GPLv3 rights, not commercial relicensing rights. One un-CLA'd patch would permanently prevent commercial distribution of that code.
- **Discretionary Contributor Indie License Award:** At Cyber System Technologies LLC's sole discretion, a natural person who signs `ICLA v1.0` in an individual capacity (not employer- or client-owned) and lands a non-trivial technical pull request may be awarded **one personal, non-transferable Founding Indie Commercial License** (subject to accepting [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md); excludes typos, docs-only edits, and automated rewrites; no cash value; program may end prospectively).

---

## 2. AI-Assisted Contributions Policy

Nuski is built for both human engineers and AI coding agents. AI-assisted pull requests are **permitted under strict human accountability**:

1. **Mandatory disclosure:** Disclose substantial generative-AI assistance, the AI tool used, and the affected files in the PR template.
2. **Human review & verification:** A human author must read, understand, compile, and test every submitted line and explain design tradeoffs during review.
3. **Provenance check:** Verify that no unauthorized third-party or copyleft snippets (e.g., from Qt, GTK, or other projects) were copied and that tool terms permit both GPLv3 and commercial distribution.
4. **No unreviewed bulk dumps:** Large, unmotivated, or poorly tested AI-generated rewrites will be closed without review.

---

## 3. Non-Negotiable Engineering Gates

Every pull request must pass all repository invariants before merge (see [AGENTS.md](AGENTS.md)):

- **Zero third-party C/C++ libraries:** Pure standard C++20 only (`DT_NEEDED` and `dlopen` allowlists strictly enforced).
- **Cyclomatic complexity ≤ 10:** Zero exemptions across `include/`, `src/`, `tests/`, and `scripts/` (C++, ObjC++, and Python) under `lizard==1.24.1`.
- **Zero compiler warnings & sanitizer clean:** Clean under `-Wall -Wextra -Wpedantic` / `/W4 /utf-8 /permissive-`, and ASan + UBSan + LSan clean on the test matrix.
- **API specification parity:** Regenerate `docs/nuski_api_spec.json` after any public header change (`scripts/check_api_spec.py`).
- **SPDX & license hygiene:** Every new source/header/template/script file must carry an exact SPDX identifier (`scripts/check_licenses.py`).
- **Binary size budget:** `nuski_minimal` stripped Release LTO binary must stay `<= 1.5 MiB`.
- **Pure Python 3 stdlib tooling:** Scripts in `scripts/` must use Python 3 standard library only.

### Local Verification Commands

Follow the [testing guide](docs/testing.md) to set up the lint environment and enable the pre-push hook. Add a regression test for each fix. Include the smallest input that reproduces the problem and describe the behavior that protects users.

```sh
python3 scripts/quality.py quick
python3 scripts/quality.py smoke
python3 scripts/quality.py all
```

Report skipped platform tests and the reason for each skip. Wait for **Nuski quality** and the applicable CLA checks before merging.

---

## 4. Bug Reports, Security Reports & Support Boundary

- **Non-security framework bugs:** Open a GitHub Issue with OS, compiler, preset, and minimal reproducer.
- **Security vulnerabilities or security-sensitive crashes:** Report **privately** per [SECURITY.md](SECURITY.md) — never in public issues.
- **Application debugging / custom consulting:** Not covered by GitHub Issues. See [SUPPORT.md](SUPPORT.md).
