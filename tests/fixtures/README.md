# Test Fixtures

- `test_sans.ttf`: Unmodified copy of upstream **Liberation Sans Regular Version 2.00.3** (SHA-256 `76873290c85776efc7250836d3b5609ea198dcbd55e315691b785eec687c58fa`; **SIL Open Font License 1.1**, see [OFL-1.1.txt](OFL-1.1.txt)). Only the filename differs; internal OpenType `name` table entries are unmodified.
- Used strictly by automated headless test suites (`ctest`) and optional development/size probe executables (`nuski_minimal`, `bench_wayland_spike`). Never linked into `Nuski::*` libraries, never installed by `cmake --install`, and excluded from the Nuski Commercial License grant. Any downstream redistribution requires independent compliance with SIL OFL 1.1.

## Release and Unicode references

`nuski-v0.2.2.json.gz` contains the exact bytes of `git show v0.2.2:docs/nuski_api_spec.json` in gzip format. The source gate uses this copy so it also works with a shallow clone or source archive. `api-reviewed.json` records exact previous changes, including defaulted parameters, moved headers, a window event variant extension and an extra tray icon field.

`nuski-v0.3.0.json.gz` preserves the corresponding API spec from v0.3.0. Its separate review list lives in `api-reviewed-v0.3.0.json`. The installed SDK test compiles and runs `starter-v0.3.0.cpp.in`, an unchanged copy of that tag’s MIT-0 starter. Keep released fixtures unchanged when updating the current template or API.

The v0.4.0 files use the same convention. The frozen starter exercises managed applications. The separate `window-v0.4.0.cpp.in` consumer implements the required window overrides and visits every input alternative from that release. Keep it unchanged when extending the framework.

The v0.4.1 maintenance release has its own API snapshot and review list. Its public specification and starter match v0.4.0 byte for byte, so both releases use the same frozen starter and window consumer.

The v0.5.0 release follows the same convention with `nuski-v0.5.0.json.gz` (from `git show v0.5.0:docs/nuski_api_spec.json`), a reviewed-change list in `api-reviewed-v0.5.0.json` (currently recording the v0.6 `UiContext::sprites` reference transition), and the standalone `consumer-v0.5.0.cpp.in` consumer exercising the exact v0.5.0 public additions (`ui::TextInputTarget`, `ui::TextInputDocument`, `LineEdit`/`RichTextEditor` target conversions, `window::TextInput*` types, `Window::setTextInputClient`/`textInputChanged`, `UiContext::setTransparentRoot`, `DockWorkspace::setPanelTransparent`, and `RichTextEditor::semanticActions`/`semanticTextInfo`). Its starter template matches v0.4.0 and v0.4.1 byte for byte, so it reuses the frozen starter from those releases. Keep released fixtures unchanged when extending the framework.

The three gzip files under `unicode/` contain the original Unicode 17.0.0 [BidiCharacterTest](https://www.unicode.org/Public/17.0.0/ucd/BidiCharacterTest.txt), [GraphemeBreakTest](https://www.unicode.org/Public/17.0.0/ucd/auxiliary/GraphemeBreakTest.txt) and [LineBreakTest](https://www.unicode.org/Public/17.0.0/ucd/auxiliary/LineBreakTest.txt) files. © 2025 Unicode, Inc. See [Unicode-3.0](../../LICENSES/Unicode-3.0.txt). The original comments and line endings are preserved so diagnostics use upstream line numbers.
