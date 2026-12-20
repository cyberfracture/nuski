# Nuski Commercial License (Summary)

**Licensor:** Cyber System Technologies LLC  
**Self-Serve Checkout & Billing (Stripe):** [https://cyberfracture.com/nuski/license](https://cyberfracture.com/nuski/license)  
**Enterprise Sales, Purchase Orders & Invoicing:** `licensing@cyberfracture.com`

> *Non-Binding Summary:* This page is an informational overview. All commercial purchases are governed strictly by the binding [Nuski Commercial EULA](legal/COMMERCIAL-EULA.md) accepted at checkout (and any mutually signed Enterprise MSA/Order Form). In any conflict, the Commercial EULA controls.

---

## When Do You Need a Commercial License?

Nuski is dual-licensed under **GNU GPLv3 (`GPL-3.0-only`)** and the **Nuski Commercial License (`LicenseRef-Nuski-Commercial`)**:

- **Open-Source / Private Track (`GPL-3.0-only` — $0):** Evaluate Nuski privately (without distributing binaries to external parties, beta testers, or separate corporate entities), or distribute free or paid applications that fully comply with **GPLv3** (including releasing the combined application under GPLv3 with Corresponding Source).
- **Commercial Track (`LicenseRef-Nuski-Commercial`):** Distribute closed-source / proprietary applications incorporating `Nuski::*` without GPLv3 copyleft obligations. Commercial licenses apply **prospectively** from the Effective Date and do not retroactively clear prior unauthorized distributions or revoke GPLv3 rights in copies already distributed under GPLv3.

### Included in Every Paid Commercial Tier
- Right to modify Nuski, statically or dynamically link `Nuski::*` into unlimited proprietary applications, and distribute compiled binaries worldwide (including through app stores and resellers) with **zero royalties**.
- **Explicit narrow patent license** (EULA §3, with standard defensive termination) on **every paid tier**.
- **No known runtime DRM, activation servers, or phone-home telemetry** (safe for air-gapped builds; subject to EULA §8).
- **AI coding assistants and unattended CI/CD runners do not consume Developer seats** (the human developer directing the AI assistant counts as a Developer).
- **Starter & DX carve-outs:** `examples/minimal_starter/**` and documentation snippets are `MIT-0`; standalone DX scripts (`scripts/nuski_api.py`, `scripts/nuski_mcp.py`, `scripts/nuski_scaffold.py`) are `MIT`.

---

## Licensing Tiers & Pricing

All self-serve tiers are billed in USD via **Stripe** (Cyber System Technologies LLC is seller of record; applicable sales tax / VAT / GST is calculated via Stripe Tax). Annual tiers are **1-year prepaid terms that do not auto-renew by default** unless you explicitly opt in at checkout.

| Tier | Price (USD) | Eligibility Boundary | Covered Versions & Deliverables |
| --- | ---: | --- | --- |
| **Community** | **$0** | GPLv3-compliant use & distribution | All 14 modules under `GPL-3.0-only`. |
| **Founding Indie** | **$100** one-time | 1 natural person (or their wholly owned 1-person LLC); `< $200,000` business Annual Gross Revenue (unrelated W-2 wages excluded); not for multi-person companies or client-owned agency work | Perpetual license for **all generally available `0.x` and `1.x` releases** (non-assignable; `2.0+` excluded). |
| **Studio** | **$700 / year** | 1 named legal entity (no Affiliates); up to **5** Developers; `< $2,000,000` Annual Gross Revenue | All releases published **on or before purchase date** plus all releases during the paid term, with **perpetual fallback**. |
| **Business** | **$2,500 / year** | 1 named legal entity (no Affiliates); up to **20** Developers; `< $10,000,000` Annual Gross Revenue | Everything in Studio + formal B2B invoice + **Commercial License Entitlement Certificate** (documenting active tier, Covered Versions, and EULA §3 patent license for compliance records — not a warranty or indemnity). |
| **Enterprise** | **From $10,000 / year** | Larger organizations, Affiliates, or OEM/SDK licensing | Custom MSA, PO / wire / Stripe Invoicing, W-9 & compliance notice packet, optional separately negotiated capped IP indemnity and maintenance/LTS SLA. |

### Key Eligibility Definitions (Summarized from EULA §§1 & 4)
- **Developer:** Any natural person (employee or contractor) who writes code against, modifies, integrates, compiles, or directs an AI assistant to write code incorporating Nuski for Licensee.
- **Annual Gross Revenue:** Greater of consolidated trailing 12-month gross receipts or cumulative external funding across Licensee and all Affiliates.
- **Growth & Grandfathering:** Revenue growth alone does not revoke vested rights to already-covered versions; exceeding Developer caps or adopting newer releases while ineligible requires upgrading first.
- **Agencies & Clients:** Studio/Business may deliver compiled binaries to clients; clients who receive source/headers, recompile Nuski, or independently redistribute the app need their own entity license.

---

## Discretionary Contributor Award

At Cyber System Technologies LLC's sole discretion, an eligible natural person who signs [ICLA v1.0](CLA.md) in an individual capacity (not employer-owned) and lands a non-trivial technical contribution may be awarded **one personal, non-transferable Founding Indie license** (subject to accepting the Commercial EULA; no cash value; excludes typos, docs, and routine automated edits). See [CONTRIBUTING.md](CONTRIBUTING.md).

---

## As-Is Provision & Support Separation

Community and all self-serve Commercial licenses (**Founding Indie**, **Studio**, **Business**) are provided **"AS IS"**, WITHOUT WARRANTY OF ANY KIND AND WITH **NO GUARANTEED SUPPORT, RESPONSE TIME, OR SLA** (subject to non-waivable statutory consumer rights where applicable). See [SUPPORT.md](SUPPORT.md) and [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md) §§6–8.

- **Checkout & Billing:** [https://cyberfracture.com/nuski/license](https://cyberfracture.com/nuski/license)
- **Binding Legal Agreement:** [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md)
- **Enterprise & Licensing Contact:** `licensing@cyberfracture.com`
