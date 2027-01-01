#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Run repeatable Nuski quality checks locally or on a clean CI runner."""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "build/quality"
SMOKE = {"test_core_runtime", "gfx_core", "window", "test_ui", "test_semantics", "test_visual_diff"}
DESKTOP = {"xcb_desktop", "kwin_scale", "kwin_ime"}
REQUIRED = SMOKE | {
    "test_single_instance",
    "test_core_data", "test_core_crypto_unicode", "test_version", "test_version_no_deprecated", "test_store_net", "test_audio", "test_os_edge_cases_core",
    "test_gfx_simd_damage", "test_gfx_font", "test_terminal_text", "test_unicode_bidi", "test_ot_shaper",
    "test_gpu_hybrid", "test_gpu_parity", "test_render_paths", "test_external_vulkan_renderer", "test_os_edge_cases_gfx", "test_canvas_charts_codecs",
    "test_gfx_codecs", "test_pdf", "test_streaming_atlas", "test_holo_fb", "test_holo_drafting", "test_holo_3d_geo", "test_holo_viewport", "test_window_close_clipboard", "test_terminal_window", "test_os_edge_cases_window", "test_window_manager", "test_application",
    "test_desktop", "test_buttons", "test_theme_buttons", "test_dialogs", "test_composition", "test_text_input",
    "test_toolbar_button", "test_appearance", "test_appearance_gallery", "test_preferences_dialog", "test_file_picker_dialog",
    "test_window_dnd_clip", "test_dataviews_rich", "test_dnd", "test_richtext",
    "test_editing", "test_block_viewport", "test_richtext_editor", "test_html", "editor_reflow", "test_desktop_controls", "test_data_chrome", "test_spec_probe",
    "test_ui_desktop_additions", "test_compact_desktop", "test_layout_spring_dsl", "test_dock", "test_i18n_rtl",
    "test_a11y_bridges", "test_os_edge_cases_ui", "test_devtools_passive_audit", "test_audit_sweep",
    "test_agent", "test_agentic_dx", "test_agent_harness_trace", "test_live_session", "bench_nuski_smoke",
    "test_bench_allocations", "benchmark_workbench", "benchmark_comparison",
    "unicode_bidi", "unicode_grapheme", "unicode_line",
    "foundation_tasks", "foundation_items", "foundation_actions", "foundation_stability",
    "desktop_trace", "property_frames", "property_trace", "property_overlays", "property_windows",
    "property_docking", "property_drag", "property_reducer",
    "api_spec_check", "api_compatibility", "license_check", "source_contracts", "test_quality", "test_api_spec_tools",
    "test_qt_migration", "test_scaffold", "test_sdk_signing", "test_nuski_mcp",
    "apex_sweep", "gallery_audit_matrix", "gallery_headless_audit",
    "gallery_apex_headless_audit", "settings_audit", "test_settings_state",
}


def lint_python():
    local = ROOT / "build/lint-venv" / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
    return os.environ.get("NUSKI_LINT_PYTHON") or (str(local) if local.is_file() else sys.executable)


def run(*args, **kwargs):
    print("+", " ".join(map(str, args)), flush=True)
    subprocess.run(args, cwd=ROOT, check=True, **kwargs)


def quick():
    for name in ("check_licenses", "check_api_spec", "check_api_compat", "check_contracts"):
        run(sys.executable, f"scripts/{name}.py")
    run(sys.executable, "scripts/benchmark_tables.py", "--check")
    run(sys.executable, "-m", "unittest", "tests/test_api_spec_tools.py", "tests/test_qt_migration.py", "tests/test_quality.py",
        "tests/test_pre_push.py", "tests/test_sdk_signing.py", "tests.test_nuski_mcp.TestProcessTransport")
    run(lint_python(), "scripts/lint_complexity.py", "--json", OUTPUT / "complexity.json")


def needs_sdk_tests(profile, platform):
    return profile == "release" or (profile == "portable" and platform in ("darwin", "win32"))


def required_tests(profile, platform, strict):
    subsets = {"smoke": SMOKE, "desktop": DESKTOP}
    if profile in subsets:
        return subsets[profile]
    names = REQUIRED.copy()
    if platform == "linux":
        names.update(("test_dbus_fd", "test_atspi_desktop", "wayland_input", "wayland_composition",
                      "wayland_privacy", "wayland_decorations", "x11_decorations", "portal_dialog"))
        if strict:
            names.add("shader_spv_check")
        if profile == "release":
            names.update(("linux_runtime_contract", "managed_minimal", "release_benchmarks"))
    if platform in ("linux", "darwin") or os.environ.get("NUSKI_ISOLATED_CLIPBOARD") in ("private", "1"):
        names.add("native_transfer")
    if platform == "win32":
        names.update(("win32_frame", "test_win32_accessibility", "native_peer", "test_gpu_warp"))
    if platform == "darwin":
        names.update(("cocoa_ime", "test_cocoa_accessibility", "test_cocoa_drop", "native_peer"))
    if needs_sdk_tests(profile, platform):
        names.update(("installed_sdk", "fetchcontent_sdk"))
    return names


def check_skips(skipped, strict):
    if skipped:
        print("Skipped tests:", ", ".join(sorted(skipped)), flush=True)
    optional = {"test_gpu_parity", "wayland_input", "wayland_composition", "wayland_privacy",
                "wayland_decorations", "x11_decorations"}
    if sys.platform == "linux":
        optional.update(("native_transfer", "test_atspi_desktop"))
    if strict and sys.platform == "linux":
        optional.clear()
    if skipped - optional:
        raise ValueError("Required tests skipped: " + ", ".join(sorted(skipped - optional)))


def skipped_case(case):
    status = case.get("status", "run")
    if status == "disabled":
        raise ValueError(f"Test disabled: {case.attrib['name']}")
    if case.find("failure") is not None or case.find("error") is not None:
        raise ValueError(f"Test failed: {case.attrib['name']}")
    if case.find("skipped") is not None:
        return True
    if status != "run":
        raise ValueError(f"Unexpected status {status} for {case.attrib['name']}")
    return False


def check_results(report, profile, strict):
    cases = list(ET.parse(report).iter("testcase"))
    names = {case.attrib["name"] for case in cases}
    missing = required_tests(profile, sys.platform, strict) - names
    if missing:
        raise ValueError("Required tests missing: " + ", ".join(sorted(missing)))
    check_skips({case.attrib["name"] for case in cases if skipped_case(case)}, strict)


def configure(profile, build):
    flags = ["-DCMAKE_COMPILE_WARNING_AS_ERROR=ON", "-DBUILD_TESTING=ON", "-DNUSKI_INSTALL=ON",
             "-DNUSKI_BUILD_TESTS=ON", "-DNUSKI_BUILD_GALLERY=ON",
             "-DCMAKE_JOB_POOLS=links=1", "-DCMAKE_JOB_POOL_LINK=links",
             f"-DPython3_EXECUTABLE={sys.executable}", f"-DNUSKI_LINT_PYTHON={lint_python()}"]
    if profile == "release":
        flags.append("-DNUSKI_REQUIRE_LTO=ON")
    if profile == "desktop":
        run("cmake", "--preset", "debug", "-B", build, "-DNUSKI_DESKTOP_INTEROP=ON", *flags)
    elif profile == "portable":
        run("cmake", "-G", "Ninja", "-S", ROOT, "-B", build, "-DCMAKE_BUILD_TYPE=RelWithDebInfo", *flags)
    else:
        run("cmake", "--preset", profile, "-B", build, *flags)


def suite(profile, jobs, strict):
    default = "sanitize" if sys.platform == "linux" else "portable"
    preset = default if profile == "smoke" else profile
    build = OUTPUT / preset
    configure(preset, build)
    subset = {"smoke": ("nuski_smoke", "smoke"), "desktop": ("nuski_desktop_interop", "interop")}
    target = ["--target", subset[profile][0]] if profile in subset else []
    # Let Ninja report independent compiler failures in a single CI run.
    diagnostics = ["--", "-k", "0"] if os.environ.get("CI") == "true" else []
    run("cmake", "--build", build, "--parallel", str(jobs), *target, *diagnostics)
    report = build / f"{profile}.xml"
    report.unlink(missing_ok=True)
    env = os.environ.copy()
    if preset == "sanitize":
        env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1",
                   UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
    labels = ["-L", "^" + subset[profile][1] + "$"] if profile in subset else []
    run("ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error",
        "--timeout", "300", "--output-junit", report, "-j", str(min(4, jobs)), *labels, env=env)
    check_results(report, profile, strict)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=("quick", "smoke", "sanitize", "portable", "release", "desktop", "all"))
    parser.add_argument("--jobs", "-j", type=int,
                        default=os.environ.get("NUSKI_JOBS", min(4, os.cpu_count() or 1)),
                        help="Build and test concurrency (default NUSKI_JOBS or up to 4 jobs)")
    parser.add_argument("--strict", action="store_true", help="Require Linux GPU, Wayland, X11 and shader checks")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("jobs must be positive")
    if args.profile in ("desktop", "sanitize") and sys.platform != "linux":
        parser.error("Use portable for native builds outside Linux")
    default = "sanitize" if sys.platform == "linux" else "portable"
    profiles = ["quick", default, "release"] if args.profile == "all" else [args.profile]
    try:
        for profile in profiles:
            if profile == "quick":
                quick()
            else:
                suite(profile, args.jobs, args.strict)
    except (OSError, ValueError, ET.ParseError, subprocess.CalledProcessError) as exc:
        print(f"Nuski quality check failed. {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
