# Governance & Open-Framework Policy

**Steward & Commercial Licensor:** Cyber System Technologies LLC  
**Contact:** `licensing@kuzki.com`

> *Informational Policy Notice:* This document describes Cyber System Technologies LLC's project stewardship and release policy. Binding contractual obligations to commercial licensees are governed solely by [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md), and binding publication covenants to contributors are governed solely by Section 5 of [CLA.md](CLA.md) and [CORPORATE-CLA.md](CORPORATE-CLA.md).

---

## 1. Open-Framework Commitment

Nuski is dual-licensed so the project can be sustainably funded while remaining genuinely open source:

1. **Public open-source availability:** Cyber System Technologies LLC intends to keep all twenty-two (22) current Nuski modules (`core`, `gfx`, `window`, `desktop`, `gpu`, `ui`, `agent`, `i18n`, `a11y`, `dock`, `canvas`, `pdf`, `editing`, `richtext`, `html`, `dialogs`, `devtools`, `store`, `net`, `app`, `audio`, `holo`) publicly available under **GNU GPLv3 (`GPL-3.0-only`)**.
2. **No retroactive revocation:** Validly granted `GPL-3.0-only` permissions in published releases and git tags are permanent and cannot be withdrawn.
3. **Contributor publication covenant:** Under Section 5 of [CLA.md](CLA.md) and [CORPORATE-CLA.md](CORPORATE-CLA.md), accepted contributions included in any generally available framework release are published in source form under `GPL-3.0-only` (or a GPLv3-compatible OSI-approved license) within 90 days of general release, subject to normal architecture evolution, hosting changes, and security/legal carve-outs.
4. **Commercial separation:** Cyber System Technologies LLC remains free to sell commercial distribution licenses, optional enterprise maintenance/SLA contracts, and independently developed commercial tools or add-ons.

---

## 2. Versioning & API Stability Policy

*(Release policy only; does not create a contractual warranty or amend the Commercial EULA.)*

- **`1.x` (`1.4.1` current; `1.0.0` GA baseline)** establishes the active `1.x` public source surface across all 22 exported CMake modules (`1.0.0` GA was promoted from `0.9.0` RC across 20 modules with zero public API declaration drift). Review changes to public headers under `include/nuski/` and exported CMake targets against the [API specification](docs/nuski_api_spec.json) and [frozen consumers](docs/compatibility.md#frozen-consumers).
- **`1.x` active stability policy:** Subsequent `1.x` minor and patch releases preserve source compatibility with `1.0.0` and earlier `1.x` baselines. Compatible additions and deprecations using `NUSKI_DEPRECATED` are allowed. Document the replacement and retain the deprecated declaration through `1.x`. Consumers should rebuild static libraries and applications together. This policy makes no binary ABI guarantee.
- **Breaking changes** must wait for the next major release. Throughout `1.x`, removing public declarations, adding pure virtual functions to existing public classes or dropping exported `Nuski::*` targets is forbidden unless a documented `security`, `platform` or `correctness` exception applies. Each exception must identify the affected API and versions, explain why the change is necessary, cite this governance section and include a migration note in the [release notes](CHANGELOG.md).
- **Commercial alignment:** Founding Indie covers all generally available `0.x` and `1.x` releases (if and when published); annual tiers receive perpetual fallback for all generally available releases published on or before the end of the active paid term.

---

## 3. Trademark Policy

**Nuski** and associated brand artwork (`docs/assets/nuski-icon.jpg`, `nuski-hero.jpg`) are trademarks of Cyber System Technologies LLC.

- You **may** truthfully state that your application is built with or compatible with Nuski.
- You **may not** use "Nuski" or confusingly similar names or logos to market a fork, competing toolkit, or commercial service in a way that suggests endorsement by Cyber System Technologies LLC without written permission.
