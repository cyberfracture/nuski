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

## Supported Releases

| Release Line | Security Triage Status |
| --- | --- |
| Latest tagged `0.x` release (`main`) | Best-effort triage |
| Older `0.x` tags | Unmaintained (upgrade to latest) |
| Enterprise LTS branches (`1.x+`) | Per separately signed Enterprise Maintenance Schedule |
