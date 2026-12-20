# Nuski Commercial End-User License Agreement (EULA)

**Licensor:** Cyber System Technologies LLC ("Licensor")  
**Registered Address:** 1182 Chisholm Trl, Gardnerville, NV 89460, USA  
**Website:** https://cyberfracture.com/nuski/license  
**Contact:** licensing@cyberfracture.com  
**Agreement Version:** 1.0 (December 19, 2026)

---

## 1. Definitions

1.1 **"Software"** means the Nuski C++20 native desktop application and UI framework source code, headers, shaders, CMake scripts, and documentation authored by or licensed to Licensor and distributed in the official Nuski release archives, excluding separately licensed third-party test fixtures (`tests/fixtures/test_sans.ttf`) and separately licensed third-party data identified in `THIRD_PARTY_NOTICES.md`.

1.2 **"Order"** means the electronic checkout order confirmation, Stripe invoice, or mutually signed Enterprise Order Form identifying Licensee's legal name, licensed tier, Effective Date, price, currency, and paid term.

1.3 **"Effective Date"** means the date Licensor confirms receipt of cleared full payment for an Order (or the date specified in a discretionary zero-fee Order issued by Licensor in writing).

1.4 **"Covered Versions"** means:
- **Founding Indie:** All generally available `0.x` and `1.x` releases of the Software (including Licensor-designated pre-releases) published by Licensor, regardless of publication date. Licensor has no obligation to publish any future release, `1.0` release, or `2.x` upgrade discount; `2.0.0` and later releases are excluded.
- **Studio, Business, and Enterprise:** All generally available releases of the Software published by Licensor **on or before the Effective Date of the applicable Order (expressly including the release current on the Effective Date)**, together with all additional generally available releases first published during Licensee's fully paid subscription term. Unpublished development branches and private builds are excluded unless expressly included in an Order.

1.5 **"Licensee Application"** means a standalone software application (or application-specific plugin or embedded component) created by or for Licensee that incorporates the Software and provides substantial independent end-user functionality, and whose primary or substantial purpose is **not** exposing the Software's general-purpose UI, rendering, or framework APIs to third-party developers.

1.6 **"Developer"** means each natural person (employee or contractor) who directly writes code against, modifies, integrates, compiles, or directs an AI coding assistant to write or modify code incorporating the Software for Licensee. Unattended CI/CD build nodes, test runners, and passive end users are not Developers. Developer limits apply to maximum concurrent individuals at any time; reassignment to replacement personnel is permitted.

1.7 **"Affiliate"** means any legal entity that directly or indirectly controls, is controlled by, or is under common control with Licensee, where "control" means ownership of more than fifty percent (50%) of voting equity or the legal power to direct management.

1.8 **"Annual Gross Revenue"** means the greater of (a) consolidated trailing twelve-month gross receipts (excluding collected sales, VAT, or GST taxes and intercompany eliminations) or (b) cumulative external equity or debt investment funding, measured across Licensee and all Affiliates. For **Founding Indie** natural persons, Annual Gross Revenue counts business and software-related gross receipts only and excludes unrelated personal W-2 employment wages.

---

## 2. Commercial License Grant & Open-Source Election

2.1 **Grant of Rights.** Subject to cleared payment of applicable fees (or issuance of a written zero-fee Order) and ongoing compliance with Sections 4 and 5, Licensor grants Licensee a **worldwide, non-exclusive, non-transferable (except under Section 10.3), royalty-free, perpetual license** (subject to Section 9) for **Covered Versions only** to:
- (a) Use, copy, compile, and modify the Software internally;
- (b) Permit employees and contractors (within Licensee's Developer cap) to exercise clause (a) solely on Licensee's behalf under written confidentiality and IP terms requiring cessation of use upon completion of the engagement;
- (c) Statically or dynamically link the Software into unlimited Licensee Applications;
- (d) Distribute compiled object code and necessary runtime binaries of Licensee Applications worldwide to unlimited end users (directly or through authorized distributors, resellers, and application stores); and
- (e) Sublicense end users to execute the incorporated Software solely in object-code form as an integrated part of the Licensee Application under end-user terms no less protective of Licensor than Sections 5 and 8.

2.2 **Prospective Election Alongside GPLv3.** Licensee may elect to receive and use Covered Versions under this Agreement rather than under `GPL-3.0-only`, including for projects previously evaluated privately. This Agreement authorizes qualifying proprietary distributions occurring **on or after the Effective Date**. It does not revoke or restrict `GPL-3.0-only` rights in copies previously distributed under GPLv3, does not retroactively cure unauthorized proprietary distributions made prior to the Effective Date (which require a separate written agreement), and does not grant rights in separately licensed third-party material. Licensor acquires no ownership or license in Licensee Applications or Licensee's modifications.

---

## 3. Patent License

Subject to Licensee's compliance with this Agreement, Licensor grants Licensee (across all paid commercial tiers) a worldwide, non-exclusive, royalty-free, perpetual (for Covered Versions, subject to Section 9) license under patent claims licensable by Licensor without payment to third parties that are necessarily infringed by the unmodified Covered Versions as supplied by Licensor, solely to exercise the rights granted in Section 2. No representation is made regarding the existence or scope of any patents or the absence of third-party patent claims. If Licensee or any Affiliate institutes patent litigation (including a cross-claim or counterclaim, other than a strictly defensive counterclaim in response to a patent suit first brought by Licensor) alleging that the Software infringes any patent, this Section 3 patent license terminates automatically as of the filing date.

---

## 4. Tier Boundaries, Agencies & Growth Rules

4.1 **Tiers.**
- **Founding Indie (`$100 USD` one-time):** One (1) natural person acting on their own account (or a single-member LLC wholly owned and operated exclusively by that same natural person), with Annual Gross Revenue strictly under `$200,000 USD`. Not valid for multi-person companies, employers, or agencies developing client-owned software. Non-assignable.
- **Studio (`$700 USD/year`):** One (1) named legal entity (excluding Affiliates), up to five (5) Developers, with Annual Gross Revenue strictly under `$2,000,000 USD`.
- **Business (`$2,500 USD/year`):** One (1) named legal entity (excluding Affiliates), up to twenty (20) Developers, with Annual Gross Revenue strictly under `$10,000,000 USD`. Includes a formal B2B invoice and a **Commercial License Entitlement Certificate** confirming Licensee's paid tier, Covered Versions, and Section 3 patent license (such certificate is factual purchase evidence only and is not a scanner-vendor waiver, legal opinion, warranty, or indemnity).
- **Enterprise (`$10,000+ USD/year`):** Scope, Affiliates, and any separate SLA or capped indemnification as specified in a mutually signed Enterprise MSA and Order Form.

4.2 **Agency & Client Deliverables.** Studio and Business Licensees may build and deliver compiled Licensee Application binaries to clients for the clients' end-user use. Contractors acquire no independent license. Any client that receives Nuski source code or headers, modifies or recompiles Nuski, or independently commercializes or redistributes the application under its own control must hold its own matching entity license unless expressly authorized in an Enterprise Order.

4.3 **Eligibility, Anti-Splitting & Grandfathering.** Licensee may not split purchases across individuals, contractors, or Affiliates to circumvent Developer or revenue limits. Eligibility is verified at purchase, renewal, and adoption of newly released versions:
- Revenue growth alone does not revoke vested rights to Covered Versions already licensed (and does not revoke a properly acquired Founding Indie license for `0.x` and `1.x` releases so long as only that single natural person develops with the Software).
- Applicable Developer caps continue to govern any ongoing development or recompilation of Covered Versions. Before exceeding Developer caps or adopting newer releases while above a tier threshold, Licensee must purchase the applicable higher tier.
- Previously lawful end-user distributions of Licensee Applications remain permanently unaffected.

---

## 5. Restrictions & Third-Party Obligations

5.1 **No Competing SDK / Wrapper Redistribution.** Licensee shall not distribute, sublicense, or expose the Software's source code, headers, static libraries, or general-purpose development functionality as a standalone UI toolkit, widget library, wrapper, binding, SDK, or hosted development platform for independent third-party development without a separately signed Enterprise OEM agreement. Any distribution failing the Licensee Application requirement in Section 1.5 is unlicensed under this Agreement.

5.2 **Third-Party & Unicode Notices.** The Software links zero third-party C/C++ libraries, but includes derived Unicode Character Database / CLDR data (`src/gfx/unicode_props.cpp`, `include/nuski/i18n/i18n.h`) governed by the Unicode License v3 (`LICENSES/Unicode-3.0.txt`). Licensee **must preserve** the Unicode copyright and permission notice both in source repositories and in associated documentation or an "About" / legal-notices display of distributed Licensee Applications.

5.3 **Test Font Exclusion.** `tests/fixtures/test_sans.ttf` (Liberation Sans Regular, SIL Open Font License 1.1) is a test fixture excluded from this commercial license and from production SDK installation. Licensee must not bundle or redistribute `tests/fixtures/test_sans.ttf` in commercial applications unless Licensee independently complies with SIL OFL 1.1.

5.4 **Trademarks.** No right is granted to use `Nuski`, `Cyber System Technologies`, or Licensor's logos in a manner implying endorsement without prior written consent.

---

## 6. Billing, Taxes, Renewals, Refunds & Consumer Rights

6.1 **Fees & Taxes.** All prices are stated in USD. Except where applicable consumer law requires tax-inclusive display, stated prices are exclusive of sales tax, VAT, GST, and withholding taxes, which are Licensee's responsibility and may be calculated and collected at checkout via Stripe Tax. Cyber System Technologies LLC is the seller of record. Licensor is responsible solely for taxes imposed on Licensor's own net income.

6.2 **Prepaid Annual Terms (Manual Renewal Default).** Studio and Business Orders cover a prepaid twelve (12) month entitlement term and **do not renew automatically** unless Licensee expressly opts into automatic renewal at checkout. Expiration of an annual term ends access to subsequent releases without terminating vested perpetual-fallback rights under Section 9.1. Where automatic renewal is expressly selected, Licensee may cancel future renewals at any time before the renewal date via the Stripe customer portal or by emailing `licensing@cyberfracture.com`, with cancellation effective at the end of the then-current paid term.

6.3 **Refunds & EU/UK Statutory Withdrawal.**
- **Business & Waived Consumer Orders:** Except where required by non-waivable law, fees are non-refundable once the Order confirmation and commercial entitlement are delivered. Accidental duplicate payments reported to `licensing@cyberfracture.com` within fourteen (14) days will be refunded in full.
- **EU/UK Consumers:** If Licensee is a consumer in the EU or UK and affirmatively consents at checkout to immediate delivery and acknowledges losing the statutory 14-day right of withdrawal, the statutory withdrawal right is waived upon delivery to the fullest extent permitted by law. If such affirmative consent was not collected, the consumer may withdraw within fourteen (14) days of purchase by emailing `licensing@cyberfracture.com`, upon which Licensor will refund the Order and the commercial license (including perpetual fallback) for that Order terminates immediately.

6.4 **Non-Payment & Chargebacks.** Commercial rights vest only upon cleared payment. If payment fails, is refunded, or is reversed by an upheld chargeback, the commercial license (including perpetual fallback) for the unpaid or reversed Order terminates immediately without cure period, leaving only publicly available open-source licenses applicable prospectively. Licensor may investigate payment disputes in good faith prior to final revocation.

---

## 7. No Telemetry, Support Separation & High-Risk Exclusion

7.1 **No Runtime DRM or Telemetry.** Licensor has not knowingly included runtime DRM, license activation servers, or phone-home telemetry in the Software. This statement is subject to Section 8.

7.2 **No Support or SLA Included.** This Agreement grants software licensing rights only and includes **no support, maintenance guarantee, bug-fix commitment, response-time SLA, or future release commitment**. Any maintenance or SLA services must be contracted separately in writing. `SUPPORT.md` and `SECURITY.md` are non-binding informational policies and do not amend this Agreement.

7.3 **High-Risk & Safety-Critical Exclusion.** THE SOFTWARE IS NOT DESIGNED, TESTED, OR CERTIFIED FOR USE IN LIFE-SUPPORT SYSTEMS, MEDICAL DIAGNOSIS OR TREATMENT, AVIATION, AIR-TRAFFIC CONTROL, NUCLEAR FACILITIES, WEAPONS SYSTEMS, OR OTHER HAZARDOUS ENVIRONMENTS WHERE SOFTWARE FAILURE COULD LEAD TO DEATH, PERSONAL INJURY, OR SEVERE PHYSICAL OR ENVIRONMENTAL DAMAGE. LICENSEE ASSUMES ALL RISK FOR ANY SUCH USE.

---

## 8. Warranty Disclaimer, Liability Cap, Non-Reliance & Indemnification

8.1 **DISCLAIMER OF WARRANTIES. TO THE MAXIMUM EXTENT PERMITTED BY APPLICABLE LAW, EXCEPT AS EXPRESSLY STATED IN A MUTUALLY SIGNED ENTERPRISE AGREEMENT, THE SOFTWARE, DOCUMENTATION, AND ANY CERTIFICATES ARE PROVIDED "AS IS," "AS AVAILABLE," AND "WITH ALL FAULTS." LICENSOR DISCLAIMS ALL WARRANTIES, EXPRESS, IMPLIED, OR STATUTORY, INCLUDING IMPLIED WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE, TITLE, QUIET ENJOYMENT, ACCURACY, AND NON-INFRINGEMENT. LICENSOR DOES NOT WARRANT THAT THE SOFTWARE WILL BE ERROR-FREE, UNINTERRUPTED, SECURE, OR COMPATIBLE WITH ANY PARTICULAR HARDWARE OR OPERATING SYSTEM.**

8.2 **EXCLUSION OF INDIRECT DAMAGES. TO THE MAXIMUM EXTENT PERMITTED BY APPLICABLE LAW, IN NO EVENT SHALL LICENSOR OR ITS MEMBER, OFFICERS, EMPLOYEES, CONTRACTORS, OR SUPPLIERS BE LIABLE UNDER ANY LEGAL THEORY (CONTRACT, TORT, NEGLIGENCE, STRICT LIABILITY, OR OTHERWISE) FOR ANY INDIRECT, INCIDENTAL, SPECIAL, CONSEQUENTIAL, EXEMPLARY, OR PUNITIVE DAMAGES, OR ANY LOSS OF PROFITS, REVENUE, BUSINESS, GOODWILL, OR DATA, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGES.**

8.3 **AGGREGATE LIABILITY CAP. TO THE MAXIMUM EXTENT PERMITTED BY APPLICABLE LAW, THE TOTAL CUMULATIVE LIABILITY OF LICENSOR AND ITS MEMBER, OFFICERS, EMPLOYEES, CONTRACTORS, AND SUPPLIERS FOR ALL CLAIMS ARISING OUT OF OR RELATING TO THE SOFTWARE, ITS MARKETING, THIS AGREEMENT, OR ANY ORDER SHALL NOT EXCEED THE GREATER OF: (A) ONE HUNDRED U.S. DOLLARS (US $100.00), OR (B) THE NON-REFUNDED LICENSE FEES ACTUALLY PAID BY LICENSEE TO LICENSOR FOR THE APPLICABLE ORDER IN THE TWELVE (12) MONTHS IMMEDIATELY PRECEDING THE FIRST EVENT GIVING RISE TO LIABILITY (AND FOR A ONE-TIME PERPETUAL FOUNDING INDIE ORDER, AT LEAST THE ONE-TIME FEE PAID REGARDLESS OF WHEN THE CLAIM ACCRUES). RELATED CLAIMS ARE AGGREGATED. THESE LIMITATIONS APPLY EVEN IF ANY LIMITED REMEDY FAILS OF ITS ESSENTIAL PURPOSE.**

8.4 **MANDATORY LAW & CONSUMER SAVINGS CLAUSE.** Nothing in this Agreement limits or excludes liability for: (i) fraud or fraudulent misrepresentation; (ii) willful misconduct; (iii) death or personal injury caused by negligence where exclusion is prohibited by law; (iv) gross negligence to the extent it cannot lawfully be limited; (v) Licensee's payment obligations, breach of Sections 4 or 5, or indemnification under Section 8.6; or (vi) any statutory consumer right or liability that cannot lawfully be excluded or limited under applicable law (including mandatory EU/UK consumer laws). If any limitation in this Section 8 is held unenforceable, it shall be reformed to the maximum enforceable limit and all remaining provisions shall survive intact.

8.5 **NON-RELIANCE.** Licensee acknowledges and agrees that it has not relied on any statement, benchmark, badge, comparative claim, roadmap, issue comment, or marketing copy outside this Agreement (including `README.md`, `COMMERCIAL-LICENSE.md`, `GOVERNANCE.md`, `SUPPORT.md`, `SECURITY.md`, or `llms.txt`), none of which constitutes a warranty or representation.

8.6 **LICENSEE INDEMNIFICATION (BUSINESS & UNLAWFUL USE).** Except where prohibited by mandatory consumer law, Licensee (including any business, Studio, Business, or Enterprise Licensee, and any Licensee engaging in unauthorized redistribution) shall defend, indemnify, and hold harmless Licensor and its member from and against third-party claims, damages, liabilities, and reasonable attorneys' fees to the extent arising from: (a) Licensee Applications or Licensee's representations regarding them; (b) Licensee's modifications or combinations with third-party materials; (c) Licensee's bundling of `tests/fixtures/test_sans.ttf` or removal of required third-party notices; (d) breach of Sections 4, 5, or 7.3; or (e) violation of applicable export, sanctions, or privacy law—excluding claims caused solely by Licensor's unmodified Software. Licensor will provide prompt written notice, allow Licensee defense control with competent counsel, and reasonably cooperate at Licensee's expense; no settlement may impose admissions, liability, or continuing obligations on Licensor without its written consent.

8.7 **NO LICENSOR INDEMNIFICATION.** Licensor assumes no obligation to defend, indemnify, or reimburse Licensee against any third-party intellectual property or other claim on any self-serve tier. Negotiated capped indemnification is available exclusively under a separately executed Enterprise MSA.

---

## 9. Term, Perpetual Fallback & Termination

9.1 **Perpetual Fallback.** Expiration or non-renewal of a Studio, Business, or Enterprise subscription ends eligibility for newer Software releases published after the paid term, while Licensee's commercial license to Covered Versions published on or before the end of the paid term survives perpetually subject to this Agreement.

9.2 **Termination for Breach.** Licensor may terminate affected commercial rights: (a) immediately without cure period for non-payment, payment reversal, intentional SDK resale violating Section 5.1, or deliberate notice stripping violating Section 5.2; or (b) upon thirty (30) days' written notice of any other material breach that remains uncured at expiration of the notice period. Upon termination for breach, Licensee must immediately cease creating and distributing new commercial builds incorporating the Software. End users' rights to lawfully distributed copies of Licensee Applications already shipped prior to termination survive. Independently applicable open-source rights in publicly released GPLv3 source code remain unaffected.

---

## 10. General Provisions

10.1 **Order of Precedence & Entire Agreement.** This Agreement and the applicable Order constitute the entire agreement regarding commercial licensing of the Software. In case of conflict, precedence is: (1) mutually signed Enterprise MSA/amendment, (2) signed Enterprise Order Form, (3) this EULA (`Version 1.0`), and (4) Stripe payment receipt (which evidences payment only). Repository summaries (`COMMERCIAL-LICENSE.md`, `README.md`, `SUPPORT.md`, `SECURITY.md`, `GOVERNANCE.md`, `llms.txt`) and Licensee purchase-order boilerplate do not amend this Agreement.

10.2 **Governing Law, Forum & Limitation Period.** This Agreement is governed by the laws of the State of Nevada, USA, without regard to conflict-of-laws rules. The United Nations Convention on Contracts for the International Sale of Goods (CISG) is expressly excluded. Subject to mandatory consumer jurisdiction rules, the state courts located in Douglas County, Nevada, and the United States District Court for the District of Nevada have exclusive jurisdiction over disputes arising under this Agreement, except that Licensor may seek injunctive relief for breach of Section 5 in any court of competent jurisdiction. To the maximum extent permitted by law, any claim under this Agreement must be filed within one (1) year after the cause of action accrues.

10.3 **Assignment.** Licensor may freely assign this Agreement in connection with a transfer of the Nuski project or business, subject to vested Licensee rights. Except for Founding Indie (which is non-assignable), Licensee may assign this Agreement to a successor acquiring substantially all assets or equity of Licensee or the Licensee Application upon written notice and the successor's written assumption of this Agreement, provided the successor upgrades to the applicable tier within thirty (30) days if consolidated Developer count or Annual Gross Revenue exceeds the licensed tier.

10.4 **Electronic Execution.** Clicking an unchecked affirmative acceptance box at checkout (recorded with Agreement version, timestamp, email, and Stripe session ID) constitutes a legally binding electronic signature under E-SIGN and UETA.

10.5 **U.S. Government Restricted Rights.** The Software is "Commercial Computer Software" and "Commercial Computer Software Documentation" under FAR 12.212 and DFARS 227.7202, licensed to U.S. Government end users strictly under the commercial rights granted herein.

10.6 **Export & Sanctions Compliance.** Licensee represents that it is not located in, organized under the laws of, or listed on any U.S. (OFAC/EAR), EU, or UK sanctioned-party or embargoed-country list and will comply with all applicable export-control laws.

10.7 **Notices, Severability, Waiver, Force Majeure, Survival & Relationship.** Notices to Licensor must be sent to `licensing@cyberfracture.com` and Cyber System Technologies LLC, 1182 Chisholm Trl, Gardnerville, NV 89460, USA (effective upon confirmed email delivery or 5 business days after postal dispatch). Notices to Licensee go to the Order email address. Failure to enforce any right is not a waiver. Neither party is liable for delays caused by events beyond reasonable control (excluding accrued payment and mandatory refund obligations). If any provision is held invalid, it shall be narrowed or severed to the minimum extent required and the remainder stays in effect. The parties are independent contractors with no third-party beneficiaries. Sections 1, 2.2, 4, 5, 6, 7, 8, 9, and 10 survive expiration or termination.
