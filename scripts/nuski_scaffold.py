#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Copy-based Nuski application and custom widget scaffolder."""

import argparse
import json
from pathlib import Path
import re
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
TEMPLATE_DIR = ROOT / "examples" / "minimal_starter"
APP_NAME_RE = re.compile(r"[A-Za-z][A-Za-z0-9_]*")
WIDGET_NAME_RE = re.compile(r"[A-Z][A-Za-z0-9]*")
APP_TEMPLATE_FILES = ("CMakeLists.txt", "main.cpp")

CPP_KEYWORDS = frozenset({
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool",
    "break", "case", "catch", "char", "char8_t", "char16_t", "char32_t", "class",
    "compl", "concept", "const", "consteval", "constexpr", "constinit", "const_cast",
    "continue", "co_await", "co_return", "co_yield", "decltype", "default", "delete",
    "do", "double", "dynamic_cast", "else", "enum", "explicit", "export", "extern",
    "false", "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable",
    "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or",
    "or_eq", "private", "protected", "public", "register", "reinterpret_cast", "requires",
    "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast",
    "struct", "switch", "template", "this", "thread_local", "throw", "true", "try",
    "typedef", "typeid", "typename", "union", "unsigned", "using", "virtual", "void",
    "volatile", "wchar_t", "while", "xor", "xor_eq",
})


class ScaffoldError(Exception):
    """A user-correctable scaffold input or destination error."""


def validate_identifier(name: str, pattern: re.Pattern, kind: str) -> None:
    if not name:
        raise ScaffoldError(f"{kind} name must not be empty")
    if pattern.fullmatch(name) is None:
        raise ScaffoldError(f"{kind} name contains invalid characters: {name!r}")
    if name in CPP_KEYWORDS or "__" in name:
        raise ScaffoldError(f"{kind} name is reserved in C++: {name!r}")


def validate_app_name(name: str) -> None:
    validate_identifier(name, APP_NAME_RE, "application")


def validate_widget_name(name: str) -> None:
    validate_identifier(name, WIDGET_NAME_RE, "widget class")


def snake_case(name: str) -> str:
    first_pass = re.sub(r"(.)([A-Z][a-z]+)", r"\1_\2", name)
    return re.sub(r"([a-z0-9])([A-Z])", r"\1_\2", first_pass).lower()


def render_file(path: Path, replacements: dict[str, str]) -> None:
    text = path.read_text(encoding="utf-8")
    for token, value in replacements.items():
        text = text.replace(token, value)
    path.write_text(text, encoding="utf-8")


def prepare_empty_directory(target: Path, force: bool) -> None:
    if target.exists() and not target.is_dir():
        raise ScaffoldError(f"target exists and is not a directory: {target}")
    if target.exists() and not force and any(target.iterdir()):
        raise ScaffoldError(f"target directory is not empty (use --force): {target}")
    target.mkdir(parents=True, exist_ok=True)


def reject_template_output(target: Path) -> None:
    resolved_target = target.resolve()
    resolved_template = TEMPLATE_DIR.resolve()
    if resolved_target == resolved_template or resolved_template in resolved_target.parents:
        raise ScaffoldError(f"output directory must not be inside the source templates: {target}")


def scaffold_new_app(name: str, output: Path, force: bool = False) -> list[str]:
    validate_app_name(name)
    target = Path(output)
    reject_template_output(target)
    prepare_empty_directory(target, force)
    replacements = {
        "__APP_NAME__": name,
        "__APP_TARGET__": name,
    }
    for filename in APP_TEMPLATE_FILES:
        destination = target / filename
        shutil.copy2(TEMPLATE_DIR / filename, destination)
        render_file(destination, replacements)
    return list(APP_TEMPLATE_FILES)


def prepare_widget_directory(output_dir: Path) -> None:
    if output_dir.exists() and not output_dir.is_dir():
        raise ScaffoldError(f"output exists and is not a directory: {output_dir}")
    output_dir.mkdir(parents=True, exist_ok=True)


def reject_widget_collision(header: Path, source: Path, force: bool) -> None:
    collisions = [path.name for path in (header, source) if path.exists()]
    if collisions and not force:
        joined = ", ".join(collisions)
        raise ScaffoldError(f"widget files already exist (use --force): {joined}")


def scaffold_new_widget(class_name: str, output: Path, force: bool = False) -> list[str]:
    validate_widget_name(class_name)
    output_dir = Path(output)
    prepare_widget_directory(output_dir)
    snake = snake_case(class_name)
    header = output_dir / f"{snake}.h"
    source = output_dir / f"{snake}.cpp"
    reject_widget_collision(header, source, force)
    shutil.copy2(TEMPLATE_DIR / "widget_template.h", header)
    shutil.copy2(TEMPLATE_DIR / "widget_template.cpp", source)
    replacements = {
        "__WIDGET_CLASS__": class_name,
        "__WIDGET_HEADER__": header.name,
        "__WIDGET_SNAKE__": snake,
    }
    render_file(header, replacements)
    render_file(source, replacements)
    return sorted((header.name, source.name))


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    subcommands = parser.add_subparsers(dest="command", required=True)

    app = subcommands.add_parser("new-app", help="copy the minimal starter application")
    app.add_argument("name", help="application identifier, for example notes_app")
    app.add_argument("--out", required=True, type=Path, help="application directory to create")
    app.add_argument("--force", action="store_true", help="overwrite files in a non-empty directory")

    widget = subcommands.add_parser("new-widget", help="create a custom Widget subclass")
    widget.add_argument("class_name", help="PascalCase C++ class name, for example CounterCard")
    widget.add_argument("--out", required=True, type=Path, help="directory for the generated files")
    widget.add_argument("--force", action="store_true", help="overwrite existing generated files")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        if args.command == "new-app":
            files = scaffold_new_app(args.name, args.out, args.force)
            name = args.name
        else:
            files = scaffold_new_widget(args.class_name, args.out, args.force)
            name = args.class_name
    except (OSError, ScaffoldError) as error:
        print(json.dumps({"error": str(error)}), file=sys.stderr)
        return 2

    payload = {
        "command": args.command,
        "name": name,
        "output": str(args.out),
        "files": files,
        "license": {
            "template": "MIT-0",
            "framework": "GPL-3.0-only OR LicenseRef-Nuski-Commercial",
            "commercialUrl": "https://cyberfracture.com/nuski/license",
        },
    }
    print(json.dumps(payload, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
