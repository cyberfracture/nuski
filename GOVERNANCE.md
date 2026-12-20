# Governance & Open-Framework Policy

**Steward & Commercial Licensor:** Cyber System Technologies LLC  
**Contact:** `licensing@cyberfracture.com`

> *Informational Policy Notice:* This document describes Cyber System Technologies LLC's project stewardship and release policy. Binding contractual obligations to commercial licensees are governed solely by [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md), and binding publication covenants to contributors are governed solely by Section 5 of [CLA.md](CLA.md) and [CORPORATE-CLA.md](CORPORATE-CLA.md).

---

## 1. Open-Framework Commitment

Nuski is dual-licensed so the project can be sustainably funded while remaining genuinely open source:

1. **Public open-source availability:** Cyber System Technologies LLC intends to keep all fourteen (14) current Nuski modules (`core`, `gfx`, `window`, `gpu`, `ui`, `agent`, `i18n`, `a11y`, `dock`, `canvas`, `pdf`, `devtools`, `store`, `net`) publicly available under **GNU GPLv3 (`GPL-3.0-only`)**.
2. **No retroactive revocation:** Validly granted `GPL-3.0-only` permissions in published releases and git tags are permanent and cannot be withdrawn.
3. **Contributor publication covenant:** Under Section 5 of [CLA.md](CLA.md) and [CORPORATE-CLA.md](CORPORATE-CLA.md), accepted contributions included in any generally available framework release are published in source form under `GPL-3.0-only` (or a GPLv3-compatible OSI-approved license) within 90 days of general release, subject to normal architecture evolution, hosting changes, and security/legal carve-outs.
4. **Commercial separation:** Cyber System Technologies LLC remains free to sell commercial distribution licenses, optional enterprise maintenance/SLA contracts, and independently developed commercial tools or add-ons.

---

## 2. Versioning & API Stability Policy

*(Release policy only; does not create a contractual warranty or amend the Commercial EULA.)*

- **`0.x` (Current — `0.1.0`):** Active pre-1.0 stabilization. Public headers under `include/nuski/` may change between `0.x` releases; public API diffs are tracked in `docs/nuski_api_spec.json` and release notes.
- **`1.0.0` and `1.x`:** Target source-compatible public API across minor releases (`1.0` → `1.1` → `1.2`), with documented exceptions where required for security, platform compatibility, or correctness fixes. Major breaking changes are deferred to `2.0.0`.
- **Commercial alignment:** Founding Indie covers all generally available `0.x` and `1.x` releases (if and when published); annual tiers receive perpetual fallback for all generally available releases published on or before the end of the active paid term.

---

## 3. Trademark Policy

**Nuski** and associated brand artwork (`docs/assets/nuski-icon.jpg`, `nuski-hero.jpg`) are trademarks of Cyber System Technologies LLC.

- You **may** truthfully state that your application is built with or compatible with Nuski.
- You **may not** use "Nuski" or confusingly similar names or logos to market a fork, competing toolkit, or commercial service in a way that suggests endorsement by Cyber System Technologies LLC without written permission.
