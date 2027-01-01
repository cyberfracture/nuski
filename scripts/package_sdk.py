#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Stage a relocatable SDK, reference apps, or source archive deterministically."""

import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
DEMOS = ("nuski_settings", "nuski_gallery", "nuski_gallery_apex")
DUAL_LICENSE = "GPL-3.0-only OR LicenseRef-Nuski-Commercial"
FIXED_ZIP_TIME = (1980, 1, 1, 0, 0, 0)
ROOT_NOTICES = ("LICENSE", "LICENSING.md", "COMMERCIAL-LICENSE.md", "THIRD_PARTY_NOTICES.md")
APP_LICENSES = ("GPL-3.0-only.txt", "LicenseRef-Nuski-Commercial.txt", "Unicode-3.0.txt")
SDK_LICENSES = APP_LICENSES + ("MIT.txt", "MIT-0.txt")
EXCLUDED_FIXTURES = ("test_sans.ttf", "OFL-1.1.txt")
EXCLUDED_FIXTURE_SET = frozenset(EXCLUDED_FIXTURES)
TEXT_SCAN_SUFFIXES = frozenset({".cmake", ".json", ".md", ".txt", ".py"})
EXAMPLE_SUFFIXES = frozenset({"", ".cpp", ".h", ".hpp", ".txt", ".cmake", ".md"})
SHARE_CORE_FILES = (
    "llms.txt",
    "AGENTS.md",
    "README.md",
    "docs/nuski_api_spec.json",
    "scripts/nuski_api.py",
    "scripts/nuski_mcp.py",
    "scripts/nuski_scaffold.py",
    "scripts/qt_migration.py",
)
ARCH_MAP = {
    "x86_64": "x86_64",
    "amd64": "x86_64",
    "x64": "x86_64",
    "aarch64": "arm64",
    "arm64": "arm64",
}
LINUX_DT_NEEDED = frozenset({"libstdc++.so.6", "libm.so.6", "libgcc_s.so.1", "libc.so.6"})
MACOS_USR_LIBS = frozenset({
    "/usr/lib/libSystem.B.dylib",
    "/usr/lib/libc++.1.dylib",
    "/usr/lib/libobjc.A.dylib",
})
MACOS_ALLOWED_PREFIXES = ("/System/Library/Frameworks/", "/usr/lib/system/")
WINDOWS_ALLOWED_DLLS = frozenset({
    "advapi32.dll",
    "bcrypt.dll",
    "cfgmgr32.dll",
    "combase.dll",
    "comctl32.dll",
    "comdlg32.dll",
    "concrt140.dll",
    "crypt32.dll",
    "d2d1.dll",
    "d3d12.dll",
    "d3dcompiler_47.dll",
    "dbghelp.dll",
    "dwmapi.dll",
    "dwrite.dll",
    "dxgi.dll",
    "gdi32.dll",
    "imm32.dll",
    "iphlpapi.dll",
    "kernel32.dll",
    "msimg32.dll",
    "msvcp140.dll",
    "msvcp140_1.dll",
    "msvcp140_2.dll",
    "msvcp140_atomic_wait.dll",
    "msvcp140_codecvt_ids.dll",
    "msvcrt.dll",
    "ntdll.dll",
    "ole32.dll",
    "oleaut32.dll",
    "opengl32.dll",
    "powrprof.dll",
    "propsys.dll",
    "rpcrt4.dll",
    "secur32.dll",
    "setupapi.dll",
    "shcore.dll",
    "shell32.dll",
    "shlwapi.dll",
    "ucrtbase.dll",
    "uiautomationcore.dll",
    "user32.dll",
    "uxtheme.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
    "vcruntime140_threads.dll",
    "version.dll",
    "windowscodecs.dll",
    "winhttp.dll",
    "winmm.dll",
    "ws2_32.dll",
})
WINDOWS_ALLOWED_PREFIXES = (
    "api-ms-win-crt-",
    "api-ms-win-core-",
    "ext-ms-win-",
)
FORBIDDEN_SIBLING_TOKEN = "link" + "ula"


def checksum(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def write_checksum_sidecar(artifact):
    sidecar = artifact.parent / f"{artifact.name}.sha256"
    sidecar.write_bytes(f"{checksum(artifact)}  {artifact.name}\n".encode("utf-8"))
    return sidecar


def normalize_arch(raw):
    cleaned = (raw or "").strip().lower()
    return ARCH_MAP.get(cleaned, cleaned or "unknown")


def is_executable_rel(relative):
    return relative.parts[0] == "bin"


def sorted_stage_paths(prefix):
    if prefix.is_symlink():
        raise ValueError(f"Unexpected SDK symlink {prefix}")
    return sorted(prefix.rglob("*"), key=lambda item: item.relative_to(prefix).as_posix())


def write_zip_entry(sdk, prefix, path):
    relative = path.relative_to(prefix)
    entry = zipfile.ZipInfo(relative.as_posix(), date_time=FIXED_ZIP_TIME)
    entry.date_time = FIXED_ZIP_TIME
    entry.create_system = 3
    mode = 0o100755 if is_executable_rel(relative) else 0o100644
    entry.external_attr = mode << 16
    entry.compress_type = zipfile.ZIP_DEFLATED
    with path.open("rb") as src, sdk.open(entry, "w") as dst:
        shutil.copyfileobj(src, dst, 1024 * 1024)


def archive(prefix, output):
    # Do not inherit the host's timestamps, umask, filesystem order or OS ID.
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as sdk:
        for path in sorted_stage_paths(prefix):
            if path.is_symlink():
                raise ValueError(f"Unexpected SDK symlink {path}")
            if path.is_file():
                write_zip_entry(sdk, prefix, path)


def path_variants(path_obj):
    variants = set()
    for candidate in (Path(path_obj), Path(path_obj).resolve()):
        posix = candidate.as_posix().rstrip("/")
        if len(posix) > 1:
            variants.add(posix.lower())
            variants.add(posix.replace("/", "\\").lower())
            variants.add(posix.replace("/", "\\\\").lower())
    return variants


def path_leak_pattern(build=None):
    home_pat = "/" + "(?:home|users)" + "/"
    win_users = r"\\users\\"
    anchored = [home_pat, win_users]
    for base in (ROOT,) if build is None else (ROOT, build):
        for variant in sorted(path_variants(base)):
            anchored.append(re.escape(variant))
    joined = "|".join(anchored)
    return re.compile(rf"(?:{FORBIDDEN_SIBLING_TOKEN}|(?<![a-z0-9_.-])(?:{joined}))", re.IGNORECASE)


def is_scannable_text_file(prefix, path):
    relative = path.relative_to(prefix)
    if relative.parts[0] == "bin":
        return False
    return path.suffix.lower() in TEXT_SCAN_SUFFIXES or path.name in ("LICENSE", "allowed_signers")


def scan_text_file_leaks(path, pattern):
    text = path.read_text(encoding="utf-8", errors="replace")
    if pattern.search(text):
        raise ValueError(f"Non-relocatable or leaked host path in {path.name}")


def verify_tree_hygiene(prefix, build=None):
    pattern = path_leak_pattern(build)
    for path in sorted_stage_paths(prefix):
        if path.is_symlink():
            raise ValueError(f"Unexpected SDK symlink {path}")
        if path.name in EXCLUDED_FIXTURE_SET:
            raise ValueError(f"Excluded test fixture in staged package: {path.name}")
        if path.is_file() and is_scannable_text_file(prefix, path):
            scan_text_file_leaks(path, pattern)


def verify_installed_headers(prefix):
    for header in (ROOT / "include").rglob("*.h*"):
        if not header.is_file():
            continue
        installed = prefix / header.relative_to(ROOT)
        if not installed.is_file() or header.read_bytes() != installed.read_bytes():
            raise ValueError(f"Incorrect installed header {header.name}")


def verify_stage(prefix, version, build=None):
    verify_installed_headers(prefix)
    versions = list(prefix.rglob("NuskiConfigVersion.cmake"))
    if len(versions) != 1 or f'set(PACKAGE_VERSION "{version}")' not in versions[0].read_text(encoding="utf-8"):
        raise ValueError("Unexpected CMake package version")
    notices = prefix / "share/licenses/Nuski"
    for file in ROOT_NOTICES:
        target = notices / file
        if not target.is_file() or target.read_bytes() != (ROOT / file).read_bytes():
            raise ValueError(f"Incorrect notice {file}")
    verify_tree_hygiene(prefix, build=build)


def copy_if_present(source, dest):
    if source.is_file():
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, dest)


def is_example_source(item):
    if item.is_symlink() or not item.is_file():
        return False
    return item.name not in EXCLUDED_FIXTURE_SET and item.suffix in EXAMPLE_SUFFIXES


def copy_example_tree(source, dest):
    if not source.is_dir():
        return
    for item in sorted(source.rglob("*")):
        if is_example_source(item):
            target = dest / item.relative_to(source)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(item, target)


def copy_license_notices(prefix, licenses=SDK_LICENSES):
    terms = prefix / "share/licenses/Nuski"
    terms.mkdir(parents=True, exist_ok=True)
    for name in ROOT_NOTICES:
        shutil.copyfile(ROOT / name, terms / name)
    license_dir = terms / "LICENSES"
    license_dir.mkdir(parents=True, exist_ok=True)
    for name in licenses:
        shutil.copyfile(ROOT / "LICENSES" / name, license_dir / name)
    (terms / "legal").mkdir(parents=True, exist_ok=True)
    shutil.copyfile(ROOT / "legal/COMMERCIAL-EULA.md", terms / "legal/COMMERCIAL-EULA.md")


def copy_assets(prefix):
    share = prefix / "share/nuski"
    for name in SHARE_CORE_FILES:
        (share / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / name, share / name)
    copy_if_present(ROOT / "scripts/verify_sdk.py", share / "scripts/verify_sdk.py")
    copy_if_present(ROOT / "release/allowed_signers", share / "keys/allowed_signers")
    (share / "docs").mkdir(parents=True, exist_ok=True)
    for doc in sorted((ROOT / "docs").glob("*.md")):
        shutil.copyfile(doc, share / "docs" / doc.name)
    for name in ("minimal_starter", "settings"):
        copy_example_tree(ROOT / "examples" / name, share / "examples" / name)
    copy_example_tree(ROOT / "tests/sdk_19mod", share / "examples/sdk_19mod")
    copy_license_notices(prefix, SDK_LICENSES)


def check_rpath_entry(entry, pattern):
    if not entry:
        return
    if not entry.startswith("$ORIGIN") or ".." in entry or pattern.search(entry):
        raise ValueError(f"Disallowed RPATH/RUNPATH entry: {entry}")


def audit_elf_dynamic(dynamic_text, build=None):
    needed = set(re.findall(r"\(NEEDED\).*?\[([^\]]+)\]", dynamic_text))
    if not needed:
        raise ValueError("No DT_NEEDED entries found in ELF binary")
    unexpected = needed - LINUX_DT_NEEDED
    if unexpected:
        raise ValueError("Unapproved DT_NEEDED entries: " + ", ".join(sorted(unexpected)))
    pattern = path_leak_pattern(build)
    for raw in re.findall(r"\((?:RPATH|RUNPATH)\).*?\[([^\]]+)\]", dynamic_text):
        for entry in raw.split(":"):
            check_rpath_entry(entry, pattern)
    return sorted(needed)


def is_allowed_macos_dep(dep):
    if ".." in dep:
        return False
    return dep in MACOS_USR_LIBS or dep.startswith(MACOS_ALLOWED_PREFIXES)


def audit_macho_otool(otool_text):
    deps = [
        line.strip().split(" (", 1)[0]
        for line in otool_text.splitlines()
        if " (compatibility version " in line
    ]
    if not deps:
        raise ValueError("No Mach-O library dependencies found in otool output")
    unexpected = sorted({dep for dep in deps if not is_allowed_macos_dep(dep)})
    if unexpected:
        raise ValueError("Unapproved macOS dylib dependencies: " + ", ".join(unexpected))
    return deps


def read_pe_sections(data, sec_base, count):
    if sec_base + count * 40 > len(data):
        raise ValueError("Truncated PE section table")
    sections = []
    for idx in range(count):
        vsize, va, raw_size, raw_ptr = struct.unpack_from("<IIII", data, sec_base + idx * 40 + 8)
        sections.append((va, max(vsize, raw_size), raw_size, raw_ptr))
    return sections


PE_IMPORT_DD_OFFSETS = {0x20B: 112, 0x10B: 96}


def validate_pe_coff(data):
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("Invalid PE MZ header")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise ValueError("Invalid PE signature")
    return pe_off


def read_pe_import_rva(data, opt, opt_size):
    if opt_size < 2 or opt + opt_size > len(data):
        raise ValueError("Truncated PE optional header")
    dd_rel = PE_IMPORT_DD_OFFSETS.get(struct.unpack_from("<H", data, opt)[0])
    if dd_rel is None or opt_size < dd_rel + 16:
        raise ValueError("Unsupported PE optional header or truncated data directories")
    if struct.unpack_from("<I", data, opt + dd_rel - 4)[0] < 2:
        raise ValueError("Missing PE import data directory")
    return struct.unpack_from("<I", data, opt + dd_rel + 8)[0]


def parse_pe_layout(data):
    pe_off = validate_pe_coff(data)
    num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt = pe_off + 24
    import_rva = read_pe_import_rva(data, opt, opt_size)
    return import_rva, read_pe_sections(data, opt + opt_size, num_sections)


def rva_to_offset(sections, rva):
    for va, span, raw_size, raw_ptr in sections:
        if va <= rva < va + span and (rva - va) < raw_size:
            return raw_ptr + (rva - va)
    raise ValueError(f"Unmapped PE RVA 0x{rva:x}")


def read_pe_cstring(data, offset):
    end = data.find(b"\x00", offset)
    if offset < 0 or end < 0:
        raise ValueError("Unterminated PE import string")
    return data[offset:end].decode("ascii")


def read_pe_imports(data):
    import_rva, sections = parse_pe_layout(data)
    if import_rva == 0:
        return []
    cursor = rva_to_offset(sections, import_rva)
    imports = []
    while cursor + 20 <= len(data):
        orig_thunk, _, _, name_rva, first_thunk = struct.unpack_from("<IIIII", data, cursor)
        if orig_thunk == 0 and name_rva == 0 and first_thunk == 0:
            break
        if name_rva == 0:
            raise ValueError("Malformed PE import descriptor with null DLL name RVA")
        name = read_pe_cstring(data, rva_to_offset(sections, name_rva))
        if len(name) > 256:
            raise ValueError("Excessive PE import DLL name")
        imports.append(name)
        cursor += 20
    return imports


def is_allowed_windows_dll(name):
    low = name.lower()
    return low in WINDOWS_ALLOWED_DLLS or (low.startswith(WINDOWS_ALLOWED_PREFIXES) and low.endswith(".dll"))


def audit_pe_imports(data):
    imports = read_pe_imports(data)
    if not imports:
        raise ValueError("No PE DLL imports found")
    unexpected = sorted({dll for dll in imports if not is_allowed_windows_dll(dll)})
    if unexpected:
        raise ValueError("Unapproved Windows DLL imports: " + ", ".join(unexpected))
    return imports


def audit_binary_imports(target, build=None):
    if sys.platform == "linux":
        out = subprocess.check_output(["readelf", "-d", target], text=True,
                                      env=dict(os.environ, LC_ALL="C"))
        audit_elf_dynamic(out, build=build)
    elif sys.platform == "darwin":
        out = subprocess.check_output(["otool", "-L", target], text=True)
        audit_macho_otool(out)
        subprocess.run(["codesign", "--verify", "--strict", target], check=True)
    elif sys.platform == "win32":
        audit_pe_imports(target.read_bytes())


def run_headless_audit(target):
    with tempfile.TemporaryDirectory() as run_cwd:
        proc = subprocess.run([target, "--headless-audit"], cwd=run_cwd,
                              capture_output=True, text=True, check=True, timeout=90)
    raw = proc.stdout.strip()
    if not raw:
        raise ValueError(f"{target.name} headless audit produced empty stdout")
    report = json.loads(raw)
    if not report.get("passed") or report.get("violations"):
        raise ValueError(f"{target.name} headless audit failed: {report}")


def stage_demos(build, prefix):
    dest = prefix / "bin"
    dest.mkdir(parents=True, exist_ok=True)
    for name in DEMOS:
        binary = name + (".exe" if sys.platform == "win32" else "")
        target = dest / binary
        shutil.copy2(build / binary, target)
        if sys.platform == "linux":
            subprocess.run(["strip", "--strip-unneeded", target], check=True)
        audit_binary_imports(target, build=build)
        run_headless_audit(target)


def git_commit(root=ROOT):
    try:
        out = subprocess.check_output(["git", "-C", str(root), "rev-parse", "HEAD"],
                                      stderr=subprocess.DEVNULL, text=True).strip().lower()
    except (OSError, subprocess.SubprocessError):
        return "unknown"
    return out if re.fullmatch(r"[0-9a-f]{40}", out) else "unknown"


def read_cmake_cache(build):
    cache_file = Path(build) / "CMakeCache.txt" if build is not None else None
    if not cache_file or not cache_file.is_file():
        return {}
    entries = {}
    for line in cache_file.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line or line.startswith(("#", "//")) or "=" not in line:
            continue
        lhs, value = line.split("=", 1)
        entries[lhs.split(":", 1)[0]] = value
    return entries


def split_compiler_field(compiler):
    if "-" in compiler:
        compiler_id, compiler_version = compiler.split("-", 1)
        return compiler_id or "unknown", compiler_version or "unknown"
    return (compiler or "unknown"), "unknown"


def default_stdlib(compiler_id, os_name, cxx_flags):
    if compiler_id == "MSVC" or os_name == "Windows":
        return "msvc-stl"
    if os_name == "Darwin" or "-stdlib=libc++" in cxx_flags:
        return "libc++"
    return "libstdc++"


def default_msvc_runtime(compiler_id, config, cache_crt):
    if compiler_id != "MSVC":
        return ""
    debug = "Debug" if config.lower() == "debug" else ""
    if cache_crt:
        return re.sub(r"\$<\$<CONFIG:(?i:Debug)>:Debug>", debug, cache_crt)
    return f"MultiThreaded{debug}DLL"


def resolve_hint(hints, metadata, key, fallback):
    value = hints.get(key)
    if value in (None, ""):
        value = metadata.get(key)
    return fallback if value in (None, "") else value


def build_toolchain(metadata, build=None):
    cache = read_cmake_cache(build)
    hints = metadata.get("toolchain") if isinstance(metadata.get("toolchain"), dict) else {}
    parsed_id, parsed_ver = split_compiler_field(metadata.get("compiler", ""))
    compiler_id = resolve_hint(hints, metadata, "compilerId",
                               cache.get("CMAKE_CXX_COMPILER_ID") or parsed_id)
    compiler_ver = resolve_hint(hints, metadata, "compilerVersion",
                                cache.get("CMAKE_CXX_COMPILER_VERSION") or parsed_ver)
    os_name = resolve_hint(hints, metadata, "os",
                           cache.get("CMAKE_SYSTEM_NAME") or platform.system())
    raw_arch = resolve_hint(hints, metadata, "arch",
                            cache.get("CMAKE_OSX_ARCHITECTURES")
                            or cache.get("CMAKE_SYSTEM_PROCESSOR")
                            or platform.machine())
    stdlib = resolve_hint(hints, metadata, "stdlib",
                          default_stdlib(compiler_id, os_name, cache.get("CMAKE_CXX_FLAGS", "")))
    msvc_crt = resolve_hint(hints, metadata, "msvcRuntime",
                            default_msvc_runtime(compiler_id, metadata.get("configuration", "Release"),
                                                 cache.get("CMAKE_MSVC_RUNTIME_LIBRARY", "")))
    macos_target = resolve_hint(hints, metadata, "macosDeploymentTarget",
                                cache.get("CMAKE_OSX_DEPLOYMENT_TARGET", ""))
    return {
        "compilerId": str(compiler_id),
        "compilerVersion": str(compiler_ver),
        "cxxStandard": int(resolve_hint(hints, metadata, "cxxStandard", 20)),
        "stdlib": str(stdlib),
        "msvcRuntime": str(msvc_crt),
        "os": str(os_name),
        "arch": normalize_arch(str(raw_arch)),
        "macosDeploymentTarget": str(macos_target),
    }


def parse_staged_targets(prefix):
    targets = set()
    for cmake_file in prefix.rglob("NuskiTargets.cmake"):
        text = cmake_file.read_text(encoding="utf-8")
        targets.update(re.findall(r"\badd_library\s*\(\s*(Nuski::[A-Za-z0-9_]+)\b", text))
    return sorted(targets)


def required_notice_paths(licenses=SDK_LICENSES):
    base = [f"share/licenses/Nuski/{name}" for name in ROOT_NOTICES]
    base.append("share/licenses/Nuski/legal/COMMERCIAL-EULA.md")
    base.extend(f"share/licenses/Nuski/LICENSES/{name}" for name in licenses)
    return sorted(base)


def collect_manifest_files(prefix, exclude):
    entries = []
    for path in sorted_stage_paths(prefix):
        if not path.is_file():
            continue
        relative = path.relative_to(prefix)
        rel_posix = relative.as_posix()
        if rel_posix == exclude:
            continue
        entries.append({
            "path": rel_posix,
            "bytes": path.stat().st_size,
            "mode": "0755" if is_executable_rel(relative) else "0644",
            "sha256": checksum(path),
        })
    return entries


def build_sdk_manifest(metadata, prefix, build=None):
    manifest = {
        "schemaVersion": 1,
        "version": metadata["version"],
        "configuration": metadata["configuration"],
        "compiler": metadata["compiler"],
        "lto": metadata["lto"],
        "tests": metadata["tests"],
        "gallery": metadata["gallery"],
        "commit": git_commit(),
        "toolchain": build_toolchain(metadata, build=build),
        "targets": parse_staged_targets(prefix),
        "licenses": {
            "framework": DUAL_LICENSE,
            "requiredNotices": required_notice_paths(SDK_LICENSES),
            "excludedFixtures": list(EXCLUDED_FIXTURES),
        },
        "files": collect_manifest_files(prefix, exclude="nuski-sdk.json"),
    }
    return manifest


def write_json_file(path, payload):
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def load_release_metadata(build):
    metadata = json.loads((build / "nuski-sdk.json").read_bytes())
    if metadata["configuration"] not in ("Release", "RelWithDebInfo"):
        raise ValueError("Package a Release or RelWithDebInfo Ninja build")
    return metadata


def package(build, output):
    metadata = load_release_metadata(build)
    version, config = metadata["version"], metadata["configuration"]
    target = f'{platform.system()}-{platform.machine()}-{metadata["compiler"]}-{config}'
    name = re.sub(r"[^A-Za-z0-9_.-]", "-", f"nuski-{version}-{target}").lower()
    output.mkdir(parents=True, exist_ok=True)
    result = output / (name + ".zip")
    with tempfile.TemporaryDirectory(dir=output) as work:
        prefix = Path(work) / "stage"
        subprocess.run(["cmake", "--install", build, "--config", config, "--prefix", prefix],
                       check=True, stdout=subprocess.DEVNULL)
        copy_assets(prefix)
        if metadata["gallery"] == "ON":
            stage_demos(build, prefix)
        write_json_file(prefix / "nuski-sdk.json", build_sdk_manifest(metadata, prefix, build=build))
        verify_stage(prefix, version, build=build)
        staged = Path(work) / result.name
        archive(prefix, staged)
        staged.replace(result)
    write_checksum_sidecar(result)
    return result


def apps_readme_text(version):
    return (
        f"Nuski Reference Applications {version}\n"
        "====================================\n\n"
        "Included executables in bin/:\n"
        "  - nuski_settings      : Reference desktop settings & document application\n"
        "  - nuski_gallery       : Core widget & layout showcase\n"
        "  - nuski_gallery_apex  : Full 19-module GPU/UI/Agent showcase\n\n"
        "Headless verification:\n"
        "  ./bin/nuski_settings --headless-audit\n"
        "  ./bin/nuski_gallery --headless-audit\n"
        "  ./bin/nuski_gallery_apex --headless-audit\n\n"
        "Licensing & third-party notices: share/licenses/Nuski/\n"
        "File integrity manifest: nuski-apps.json\n"
    )


def build_apps_manifest(metadata, prefix, build=None):
    return {
        "schemaVersion": 1,
        "version": metadata["version"],
        "configuration": metadata["configuration"],
        "compiler": metadata["compiler"],
        "lto": metadata.get("lto", "OFF"),
        "commit": git_commit(),
        "toolchain": build_toolchain(metadata, build=build),
        "apps": list(DEMOS),
        "licenses": {
            "framework": DUAL_LICENSE,
            "requiredNotices": required_notice_paths(APP_LICENSES),
            "excludedFixtures": list(EXCLUDED_FIXTURES),
        },
        "files": collect_manifest_files(prefix, exclude="nuski-apps.json"),
    }


def package_reference_apps(build, output):
    metadata = load_release_metadata(build)
    if metadata.get("gallery") != "ON":
        raise ValueError("Reference apps require NUSKI_BUILD_GALLERY=ON")
    version = metadata["version"]
    toolchain = build_toolchain(metadata, build=build)
    os_tag = toolchain["os"].lower()
    arch_tag = toolchain["arch"]
    name = re.sub(r"[^A-Za-z0-9_.-]", "-", f"nuski-apps-{version}-{os_tag}-{arch_tag}").lower()
    output.mkdir(parents=True, exist_ok=True)
    result = output / (name + ".zip")
    with tempfile.TemporaryDirectory(dir=output) as work:
        prefix = Path(work) / "apps"
        prefix.mkdir(parents=True, exist_ok=True)
        stage_demos(build, prefix)
        copy_license_notices(prefix, APP_LICENSES)
        (prefix / "README.txt").write_text(apps_readme_text(version), encoding="utf-8")
        write_json_file(prefix / "nuski-apps.json", build_apps_manifest(metadata, prefix, build=build))
        verify_tree_hygiene(prefix, build=build)
        staged = Path(work) / result.name
        archive(prefix, staged)
        staged.replace(result)
    write_checksum_sidecar(result)
    return result


def detect_project_version(root=ROOT):
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"\bproject\s*\(\s*Nuski\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)\b", cmake)
    if not match:
        raise ValueError("Unable to detect Nuski version from CMakeLists.txt")
    return match.group(1)


def compress_deterministic_gzip(tar_path, gz_path):
    with tar_path.open("rb") as src, gz_path.open("wb") as raw_dst:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw_dst, compresslevel=9, mtime=0) as gz:
            shutil.copyfileobj(src, gz, 1024 * 1024)


def package_source_archive(output, version, ref="HEAD"):
    safe_ver = re.sub(r"[^A-Za-z0-9_.-]", "-", version)
    output.mkdir(parents=True, exist_ok=True)
    result = output / f"nuski-{safe_ver}-src.tar.gz"
    with tempfile.TemporaryDirectory(dir=output) as work:
        tar_file = Path(work) / "source.tar"
        staged = Path(work) / result.name
        subprocess.run(
            ["git", "-C", str(ROOT), "-c", "tar.umask=0022", "archive",
             "--format=tar", f"--prefix=nuski-{safe_ver}/", "-o", str(tar_file), ref],
            check=True,
        )
        compress_deterministic_gzip(tar_file, staged)
        staged.replace(result)
    write_checksum_sidecar(result)
    return result


def resolve_source_version(build, explicit_version):
    if explicit_version:
        return explicit_version
    if build is not None and (build / "nuski-sdk.json").is_file():
        return json.loads((build / "nuski-sdk.json").read_bytes())["version"]
    return detect_project_version(ROOT)


def require_build_dir(build, flag_label):
    if build is None:
        raise ValueError(f"build directory is required for {flag_label}")
    return build


def run_cli(args):
    build = args.build.resolve() if args.build else None
    default_out = (build / "packages") if build else (ROOT / "build/packages")
    output = (args.output or default_out).resolve()
    outputs = []
    if not args.reference_apps and not args.source_archive:
        outputs.append(package(require_build_dir(build, "SDK packaging"), output))
    if args.reference_apps:
        outputs.append(package_reference_apps(require_build_dir(build, "--reference-apps"), output))
    if args.source_archive:
        outputs.append(package_source_archive(output, resolve_source_version(build, args.version), args.ref))
    return outputs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, nargs="?", help="CMake Release build directory")
    parser.add_argument("--output", type=Path, help="Output directory for generated archives")
    parser.add_argument("--reference-apps", action="store_true", help="Package standalone reference apps ZIP")
    parser.add_argument("--source-archive", action="store_true", help="Package deterministic source tar.gz")
    parser.add_argument("--version", help="Explicit version string for --source-archive")
    parser.add_argument("--ref", default="HEAD", help="Git ref for --source-archive (default: HEAD)")
    args = parser.parse_args()
    try:
        for artifact in run_cli(args):
            print(artifact)
    except ValueError as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
