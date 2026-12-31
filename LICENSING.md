# Licensing Map

**Copyright (c) 2026 Cyber System Technologies LLC**

Nuski is dual-licensed so open-source developers can build and distribute GPLv3-compliant software freely while commercial teams can purchase proprietary distribution rights.

## Per-Path Licensing Breakdown

| Path / Scope | SPDX Expression | Notes |
| --- | --- | --- |
| Framework C++, ObjC++, CMake, shaders & tests (`include/nuski/**`, `src/**`, `tests/**`, `cmake/**`, `CMakeLists.txt`) **excluding** the separately mapped files below | `GPL-3.0-only OR LicenseRef-Nuski-Commercial` | Available under verbatim [LICENSE](LICENSE) (`GPL-3.0-only`) or a valid paid [Commercial EULA](legal/COMMERCIAL-EULA.md). |
| Derived Unicode / CLDR tables (`src/gfx/unicode_props.cpp`, `include/nuski/i18n/i18n.h`) | `(GPL-3.0-only OR LicenseRef-Nuski-Commercial) AND Unicode-3.0` | Nuski C++ implementation is dual-licensed; embedded Unicode/CLDR data requires preserving the Unicode License v3 notice ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), [LICENSES/Unicode-3.0.txt](LICENSES/Unicode-3.0.txt)). |
| Starter templates (`examples/minimal_starter/**`) | `MIT-0` | Reusable and modifiable without attribution; your original additions remain yours. Linking `Nuski::*` libraries remains governed by GPLv3 or a Commercial EULA. |
| Code snippets in documentation (`README.md`, `llms.txt`, `AGENTS.md`, `docs/*.md`) | `MIT-0` (code snippets only) | Copy-pasteable API and CMake snippets are `MIT-0` so developers and AI agents can reuse them freely. Linking `Nuski::*` remains governed by GPLv3 or a Commercial EULA. Prose and `docs/assets/*` artwork remain Copyright 2026 Cyber System Technologies LLC. |
| Standalone Python DX & MCP tooling (`scripts/nuski_api.py`, `scripts/nuski_mcp.py`, `scripts/nuski_scaffold.py`, `scripts/verify_sdk.py`) | `MIT` | Permissively licensed standalone developer tools (see [LICENSES/MIT.txt](LICENSES/MIT.txt)). |
| Benchmark suite sources (`benchmarks/**`, `scripts/benchmark*.py`, `src/workbench/**`) | `GPL-3.0-only OR LicenseRef-Nuski-Commercial` | Optional comparison programs build separately. Qt, Slint, Dear ImGui, GLFW, Tauri and their dependencies retain their own licenses and are outside the Nuski SDK. |
| Repository build/lint scripts (`scripts/check_api_spec.py`, `scripts/check_licenses.py`, `scripts/compile_shaders.py`, `scripts/gen_api_spec.py`, `scripts/lint_complexity.py`, `scripts/run_virtual_wayland.py`) | `GPL-3.0-only OR LicenseRef-Nuski-Commercial` | Repository maintenance scripts. |
| Development & test font fixture (`tests/fixtures/test_sans.ttf`) | `OFL-1.1` | Unmodified Liberation Sans Regular v2.00.3; excluded from the commercial grant and SDK installation. See [tests/fixtures/OFL-1.1.txt](tests/fixtures/OFL-1.1.txt). |

## Complete License & Policy Documents

- Root open-source license: [LICENSE](LICENSE) (verbatim GNU General Public License v3.0)
- Commercial overview & pricing summary (non-binding): [COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md)
- Binding Commercial EULA: [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md)
- Individual & Corporate CLAs: [CLA.md](CLA.md) (`ICLA v1.0`), [CORPORATE-CLA.md](CORPORATE-CLA.md) (`CCLA v1.0`)
- Governance & release policy: [GOVERNANCE.md](GOVERNANCE.md)
- Support & security policies: [SUPPORT.md](SUPPORT.md), [SECURITY.md](SECURITY.md)
- Third-party notices & runtime dependency inventory: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
- Canonical license texts: [LICENSES/](LICENSES/)
