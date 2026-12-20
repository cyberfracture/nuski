## Summary

<!-- Describe what this PR changes and why. Link any related issue. -->

## Contributor License Agreements (Required Before Merge)

- [ ] **Individual CLA (always required):** I (and any `Co-authored-by:` authors) have read and signed `CLA.md` (`ICLA v1.0`).
- [ ] **Employer / Entity Ownership Check (check ONE):**
  - [ ] No employer, client, university, or other entity owns or claims rights in this contribution.
  - [ ] An employer or other entity owns rights in this contribution, AND that entity has executed `CORPORATE-CLA.md` (`CCLA v1.0`) listing my GitHub username on Schedule A.

## AI-Assisted Contribution Disclosure (Select ONE)

- [ ] **No** substantial generative-AI code or tests were used in this PR.
- [ ] **Yes**, substantial generative-AI assistance was used (Tool(s): `___`, Affected files: `___`). I personally reviewed, compiled, and tested every line, verified tool terms permit both GPLv3 and commercial distribution, and confirmed no unauthorized third-party or copyleft snippets were copied.

## Engineering Quality Gates

- [ ] Zero third-party C/C++ libraries added; Linux `DT_NEEDED` and `dlopen` allowlists preserved.
- [ ] `cmake --build --preset sanitize --target complexity-lint` passes (max CCN ≤ 10, 0 violations).
- [ ] `ctest --preset sanitize --output-on-failure` passes with 0 compiler warnings and 0 sanitizer issues.
- [ ] `python3 scripts/check_api_spec.py` passes (regenerated `docs/nuski_api_spec.json` if public headers changed).
- [ ] `python3 scripts/check_licenses.py` passes (exact SPDX headers present on all new/modified files).
