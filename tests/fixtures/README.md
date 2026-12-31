# Test Fixtures

- `test_sans.ttf`: Unmodified copy of upstream **Liberation Sans Regular Version 2.00.3** (SHA-256 `76873290c85776efc7250836d3b5609ea198dcbd55e315691b785eec687c58fa`; **SIL Open Font License 1.1**, see [OFL-1.1.txt](OFL-1.1.txt)). Only the filename differs; internal OpenType `name` table entries are unmodified.
- Used strictly by automated headless test suites (`ctest`) and optional development/size probe executables (`nuski_minimal`, `bench_wayland_spike`). Never linked into `Nuski::*` libraries, never installed by `cmake --install`, and excluded from the Nuski Commercial License grant. Any downstream redistribution requires independent compliance with SIL OFL 1.1.

## Release baselines

`nuski-v0.2.2.json.gz` contains the exact bytes of `git show v0.2.2:docs/nuski_api_spec.json` in gzip format. The source gate uses this copy so it also works with a shallow clone or source archive. `api-reviewed.json` records exact previous changes, including defaulted parameters, moved headers, a window event variant extension and an extra tray icon field.

`nuski-v0.3.0.json.gz` preserves the corresponding API spec from v0.3.0. Its separate review list lives in `api-reviewed-v0.3.0.json`. The installed SDK test compiles and runs `starter-v0.3.0.cpp.in`, an unchanged copy of that tag’s MIT-0 starter. Keep released fixtures unchanged when updating the current template or API.

The v0.4.0 files use the same convention. The frozen starter exercises managed applications. The separate `window-v0.4.0.cpp.in` consumer implements the required window overrides and visits every input alternative from that release. Keep it unchanged when extending the framework.

The v0.4.1 maintenance release has its own API snapshot and review list. Its public specification and starter match v0.4.0 byte for byte, so both releases use the same frozen starter and window consumer.

The v0.5.0 release follows the same convention with `nuski-v0.5.0.json.gz` (from `git show v0.5.0:docs/nuski_api_spec.json`), a reviewed-change list in `api-reviewed-v0.5.0.json` (currently recording the v0.6 `UiContext::sprites` reference transition), and the standalone `consumer-v0.5.0.cpp.in` consumer exercising the exact v0.5.0 public additions (`ui::TextInputTarget`, `ui::TextInputDocument`, `LineEdit`/`RichTextEditor` target conversions, `window::TextInput*` types, `Window::setTextInputClient`/`textInputChanged`, `UiContext::setTransparentRoot`, `DockWorkspace::setPanelTransparent`, and `RichTextEditor::semanticActions`/`semanticTextInfo`). Its starter template matches v0.4.0 and v0.4.1 byte for byte, so it reuses the frozen starter from those releases. Keep released fixtures unchanged when extending the framework.

The v0.6.0 release follows the same convention with `nuski-v0.6.0.json.gz` (from `git show v0.6.0:docs/nuski_api_spec.json`), an empty reviewed-change list in `api-reviewed-v0.6.0.json`, and the standalone `consumer-v0.6.0.cpp.in` consumer exercising the exact v0.6.0 public additions (`dock::DockChromeStyle`, `DockWorkspace::setChromeStyle`/`chromeStyle`/`setPanelTitle`/`tabDoubleClicked`/`tabContextMenuRequested`, `gfx::FontFace::hasColorGlyph`/`isFixedPitch`, `gfx::FontMetrics` monospace/decoration metrics, `gfx::defaultMonospaceFont`, `gfx::eastAsianCellWidth`, `ui::GlyphAtlasCache::setMaxPages`, `ui::LineEdit::canUndo`/`canRedo`, `ui::UiContext::sprites` reference field, `window::LayerShellConfig`/`LayerAnchor`/`LayerKeyboardMode`/`LayerShellLayer`/`WindowRole::LayerSurface`, `window::Key::Kp0`, `KeyEvent::keysym`/`baseKeysym`, `NativeSurfaceHandle::scale120`, `Window::presentationState`, and `gpu::ExternalVulkanConfig`/`ExternalVulkanRenderer`). Its starter template matches v0.4.0 through v0.5.0 byte for byte, so it reuses the frozen starter from those releases. Keep released fixtures unchanged when extending the framework.

| Baseline | API snapshot | Reviewed changes | Frozen SDK consumer |
| --- | --- | --- | --- |
| v0.7.0 | `nuski-v0.7.0.json.gz` | `api-reviewed-v0.7.0.json` (empty) | `consumer-v0.7.0.cpp.in` covers list and table updates, rich text, image caching, atlas changes and presenter threading. |
| v0.8.0 | `nuski-v0.8.0.json.gz` | `api-reviewed-v0.8.0.json` (empty) | `consumer-v0.8.0.cpp.in` checks the minimum SDK version, version ordering, and agreement between headers and the linked library. It declares a deprecated function without calling it. |
| v0.9.0 | `nuski-v0.9.0.json.gz` | `api-reviewed-v0.9.0.json` (empty) | `consumer-v0.9.0.cpp.in` covers the 20-module RC freeze across `Nuski::core` version parity (`NUSKI_VERSION_AT_LEAST(0, 9, 0)`), `Nuski::editing` (`Selection`, `plan`, `transformLines`, `Lines`, `PieceBuffer`, `TextPage`, `Checkpoint`), `Nuski::gfx::EditorRow`, `Nuski::richtext::BlockViewport`, and `Nuski::window::Window` presentation clock and refresh queries. |
| v1.0.0 | `nuski-v1.0.0.json.gz` | `api-reviewed-v1.0.0.json` (empty) | `consumer-v1.0.0.cpp.in` anchors the permanent 1.x GA baseline (`NUSKI_VERSION_AT_LEAST(1, 0, 0)`, runtime/header version parity, `Nuski::editing`, `Nuski::gfx::EditorRow`, `Nuski::richtext::BlockViewport`, headless DSL + passive audit, and `Nuski::window::Window` presentation queries). |
| v1.1.0 | `nuski-v1.1.0.json.gz` | `api-reviewed-v1.1.0.json` (empty) | `consumer-v1.1.0.cpp.in` covers `NUSKI_VERSION_AT_LEAST(1, 1, 0)`, header/runtime version parity, `DockWorkspace::setPanelTabStripVisible`, headless `Window::setAlwaysOnTop`/`setIdleInhibit`, `CursorShape::Hidden`, `MouseButton::X1`/`X2`, and media/volume `Key` values. |
| v1.2.0 | `nuski-v1.2.0.json.gz` | `api-reviewed-v1.2.0.json` (empty) | `consumer-v1.2.0.cpp.in` covers `NUSKI_VERSION_AT_LEAST(1, 2, 0)`, header/runtime version parity, synthetic WAV decoding and `AudioMixer` playback/rendering, `HoloFb` drafting primitives, annotated `HoloViewport` two-stage rendering, `ui::Spring2D`, sprite `PrimFlag` values, and `UiContext::setCursorOverride`. |
| v1.3.0 | `nuski-v1.3.0.json.gz` | `api-reviewed-v1.3.0.json` (empty) | `consumer-v1.3.0.cpp.in` checks version parity, globe bounds, spherical interpolation and the three new cartographic drawing helpers. |
| v1.4.0 | `nuski-v1.4.0.json.gz` | `api-reviewed-v1.4.0.json` (empty) | `consumer-v1.4.0.cpp.in` checks GPU-first defaults, Metal pacing and drawable wait reporting. |

## Release freeze

`v0.9.0` froze the documented public API across all 20 exported `Nuski::` modules
as the release candidate baseline (`nuski-v0.9.0.json.gz`, empty
`api-reviewed-v0.9.0.json`, and standalone `consumer-v0.9.0.cpp.in`). Promoting
`v0.9.0` RC to `v1.0.0` GA proved zero public API declaration drift via
`python3 scripts/check_api_compat.py --exact v0.9.0` (byte-for-byte identity
between `docs/nuski_api_spec.json` and `nuski-v0.9.0.json.gz`) alongside all
prior baselines, and registered the permanent `v1.0.0` GA baseline
(`nuski-v1.0.0.json.gz`, empty `api-reviewed-v1.0.0.json`, and `consumer-v1.0.0.cpp.in`)
enforced under the structured `v1.*` exception rules. Review each affected
baseline separately and document any approved change with a migration example.
Keep released snapshots and consumer sources unchanged.

For each release tag, capture the raw bytes of `git show <tag>:docs/nuski_api_spec.json`.
Write `nuski-<tag>.json.gz` with `gzip.compress(raw, mtime=0)` and verify that
decompression reproduces those bytes exactly. Start `api-reviewed-<tag>.json`
with an empty array and add a standalone `consumer-<tag>.cpp.in`. Register the
baseline in `scripts/check_api_compat.py` and the consumer in `tests/sdk/CMakeLists.txt`.
Retain the 1.0.0 baseline and every subsequent minor-release baseline throughout
1.x under the [source compatibility policy](../../docs/compatibility.md).

## Unicode references

The three gzip files under `unicode/` contain the original Unicode 17.0.0 [BidiCharacterTest](https://www.unicode.org/Public/17.0.0/ucd/BidiCharacterTest.txt), [GraphemeBreakTest](https://www.unicode.org/Public/17.0.0/ucd/auxiliary/GraphemeBreakTest.txt) and [LineBreakTest](https://www.unicode.org/Public/17.0.0/ucd/auxiliary/LineBreakTest.txt) files. © 2025 Unicode, Inc. See [Unicode-3.0](../../LICENSES/Unicode-3.0.txt). The original comments and line endings are preserved so diagnostics use upstream line numbers.
