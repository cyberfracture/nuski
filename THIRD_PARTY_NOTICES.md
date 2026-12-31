# Third-Party Notices & Runtime Dependency Inventory

**Copyright (c) 2026 Cyber System Technologies LLC**

> *Informational Notice Inventory:* This document records third-party data, test fixtures, and platform runtime dependencies used by the Nuski repository. It is not a certified legal Software Bill of Materials (SBOM) or non-infringement warranty.

---

## 1. Zero Bundled Third-Party C/C++ Framework Libraries

Nuski is written in standard C++20 and links or vendors **zero third-party C/C++ framework libraries** (`HarfBuzz`, `FreeType`, `ICU`, `Skia`, `OpenSSL`, `SQLite`, `libdbus`, `PCRE2`, etc. are not linked or bundled).

### Platform Runtime & OS System Dependencies
- **Linux `DT_NEEDED` allowlist (`readelf -d`):** `libstdc++.so.6`, `libm.so.6`, `libgcc_s.so.1`, `libc.so.6`
- **Linux runtime `dlopen` allowlist:** `libwayland-client.so.0`, `libxcb.so.1`, `libxkbcommon.so.0`, `libvulkan.so.1`, `libpulse-simple.so.0`, `libasound.so.2`
- **Windows OS SDK libraries:** `ws2_32`, `advapi32`, `bcrypt`, `shell32`, `user32`, `gdi32`, `imm32`, `comdlg32`, `dwmapi`, `ole32`, `oleaut32`, `uiautomationcore`, `d3d12`, `dxgi`, `winmm`
- **macOS OS frameworks:** `CoreFoundation`, `Foundation`, `AppKit`, `QuartzCore`, `CoreGraphics`, `Metal`, `AudioToolbox`
- **ABI declarations:** `src/gpu/vk_abi.h` and `src/window/xkb_helper.h` declare minimal OS C ABI subsets directly without vendoring Khronos Vulkan SDK or libxkbcommon headers.

---

## 2. Derived Unicode & CLDR Data (`Unicode-3.0`)

The compressed [Unicode 17.0.0 test data](https://www.unicode.org/Public/17.0.0/ucd/) in `tests/fixtures/unicode` is © 2025 Unicode, Inc., distributed under [Unicode-3.0](LICENSES/Unicode-3.0.txt). The original notices remain in each file.

- **Files:** `src/gfx/unicode_props.cpp` (Unicode character property, BiDi, line-break, and grapheme tables), `include/nuski/i18n/i18n.h` (CLDR cardinal and ordinal plural rules for 82 locales).
- `src/core/unicode_norm.cpp` contains normalization and case-mapping tables derived from the Unicode 16.0.0 Character Database. © 2024 Unicode, Inc. [Unicode 16.0.0 data notice](https://www.unicode.org/Public/16.0.0/ucd/ReadMe.txt).
- **License:** **Unicode License v3 (`Unicode-3.0`)** — full text installed with the SDK at [LICENSES/Unicode-3.0.txt](LICENSES/Unicode-3.0.txt).
- **Distribution Notice (Required for Commercial & GPLv3 Distributions):** Applications incorporating Nuski must preserve the Unicode copyright and permission notice below in source distributions and in associated documentation or an "About" / legal-notices display:
  > Copyright © 2004-2023 Unicode, Inc. All rights reserved.  
  > Licensed under the Unicode License v3 reproduced in `LICENSES/Unicode-3.0.txt`.

---

## 3. Development & Test Font Fixture (`OFL-1.1` — Excluded from SDK & Commercial Grant)

- **File:** `tests/fixtures/test_sans.ttf`
- **Verified Identity:** Unmodified upstream **Liberation Sans Regular Version 2.00.3** (`407,860` bytes; SHA-256 `76873290c85776efc7250836d3b5609ea198dcbd55e315691b785eec687c58fa`; internal OpenType `name` table untouched with `Liberation Sans` / `Licensed under the SIL Open Font License, Version 1.1`). Only the repository filename differs.
- **Usage:** Used solely by automated headless test suites (`ctest`) and optional development/size probe executables (`nuski_minimal`, `bench_wayland_spike`). It is **excluded** from `Nuski::*` libraries, SDK installation (`cmake --install`), and the Nuski Commercial License grant.
- **License:** **SIL Open Font License 1.1 (`OFL-1.1`)** — full copyright notice and license text are provided in [tests/fixtures/OFL-1.1.txt](tests/fixtures/OFL-1.1.txt) and [LICENSES/OFL-1.1.txt](LICENSES/OFL-1.1.txt). Any modification to the font file must remove the Reserved Font Names (`Liberation`, `Arimo`, `Tinos`, `Cousine`) from its internal name table per OFL §3.
- **Copyright:**
  - Digitized data copyright (c) 2010 Google Corporation with Reserved Font Names Arimo, Tinos and Cousine.
  - Copyright (c) 2012 Red Hat, Inc. with Reserved Font Name Liberation.

---

## 4. Development & Build Tools (Not Bundled or Distributed)

- **`lizard==1.24.1`** (`requirements-lint.txt`): MIT-licensed static complexity analyzer invoked solely by the optional `complexity-lint` target during development/CI. Not bundled, linked, or distributed with Nuski.
- The optional [comparison programs](docs/benchmarks.md) use Qt, Slint, Dear ImGui, GLFW, Tauri and system WebViews. These are separate executables. Nuski and the workbench do not link them. The [peer CMake project](benchmarks/peers/CMakeLists.txt) specifies the C++ downloads and checksums, and the [Cargo lockfile](benchmarks/Cargo.lock) lists Rust dependencies.
- **Shader compilers (`glslc`, `spirv-val`, `xcrun metal`, `fxc`):** Invoked offline via `scripts/compile_shaders.py` or OS SDK build rules. Editable shader sources (`src/shaders/ui_sdf.vert`, `ui_sdf.frag`, `ui_sdf.metal`, `ui_sdf.hlsl`) are maintained in-tree alongside generated SPIR-V headers (`ui_sdf_vert.spv.h`, `ui_sdf_frag.spv.h`) to support Corresponding Source distribution under GPLv3 (distributors remain responsible for full GPLv3 §1/§6 Corresponding Source compliance for their combined applications).

---

## 5. Trademarks

- **Nuski** and **Cyber System Technologies** are trademarks of Cyber System Technologies LLC.
- **Qt** is a registered trademark of The Qt Company Ltd. and/or its subsidiaries.
- All other product names, logos, and brands are property of their respective owners and are used for identification and comparison purposes only.
