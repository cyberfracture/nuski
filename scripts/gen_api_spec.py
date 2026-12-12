#!/usr/bin/env python3
"""Summarize Nuski public C++ declarations without compiling or loading headers."""

import argparse
import json
from pathlib import Path
import re

INCLUDE = Path(__file__).resolve().parents[1] / "include"
LEXEME = re.compile(
    r'//[^\n]*|/\*.*?\*/|^\s*#[^\n]*|"(?:\\.|[^"\\])*"|'
    r"'(?:\\.|[^'\\])*'|::|[{}();]|(?:public|protected|private)\s*:",
    re.MULTILINE | re.DOTALL,
)
TYPE = re.compile(
    r"^(?:template\s*<.*?>\s*)?(namespace|class|struct|enum)"
    r"\s+(?:(?:class|struct)\s+|alignas\([^)]*\)\s*)?(\w+(?:::\w+)*)\b"
)
ACCESS = {"private:", "protected:", "public:"}


def clean(text):
    def replace(match):
        token = match.group().lstrip()
        return " " if token.startswith(("//", "/*", "#")) else match.group()
    return LEXEME.sub(replace, text)


def delimiters(text):
    """Ignore braces and semicolons inside argument lists and defaults."""
    parens = 0
    for match in LEXEME.finditer(text):
        token = match.group()
        if token in ("(", ")"):
            parens += 1 if token == "(" else -1
        elif parens == 0:
            yield match


def declarations(text):
    """Yield declarations with optional bodies, skipping inline implementations."""
    start = depth = 0
    for match in delimiters(text):
        token = match.group()
        if token == "{":
            if depth == 0:
                opening = match.start()
            depth += 1
        elif token == "}":
            depth -= 1
            if depth == 0:
                yield text[start:opening], text[opening + 1:match.start()]
                start = match.end()
        elif depth == 0 and token in ACCESS | {";"}:
            yield text[start:match.end()], None
            start = match.end()


def method(signature):
    if signature.startswith(("using ", "friend ", "static_assert", "typedef ")):
        return None
    # Omit member initializer lists while keeping scope resolution operators.
    signature = re.split(r"(?<!:):(?!:)", signature, maxsplit=1)[0].strip()
    if "(" not in signature or ")" not in signature:
        return None
    prefix = signature.split("(")[0]
    if "=" in prefix and "operator" not in prefix:
        return None
    return signature.rstrip(";")


def record_type(spec, scope, kind, name, body, header):
    full = "::".join(filter(None, (scope, name)))
    if kind == "namespace":
        spec["namespaces"].add(full)
        scan(spec, full, body, header)
    elif kind == "enum":
        names = [match.group(1) for match in re.finditer(r"(?:^|,)\s*(\w+)", body)]
        spec["enums"][full] = {"header": header, "values": names}
    else:
        key = "classes" if kind == "class" else "structs"
        item = {"header": header, "methods": []}
        spec[key][full] = item
        scan(spec, full, body, header, item["methods"], kind == "struct")


def scan(spec, scope, text, header, methods=None, public=True):
    for raw, body in declarations(text):
        signature = " ".join(raw.split())
        if signature in ACCESS:
            public = signature == "public:"
            continue
        if not public:
            continue
        match = TYPE.match(signature)
        if match and body is not None:
            record_type(spec, scope, *match.groups(), body, header)
        elif methods is not None:
            value = method(signature)
            if value:
                methods.append(value)


def generate():
    spec = {"namespaces": set(), "classes": {}, "structs": {}, "enums": {}}
    for path in sorted((INCLUDE / "nuski").rglob("*.h")):
        header = path.relative_to(INCLUDE).as_posix()
        scan(spec, "", clean(path.read_text(encoding="utf-8")), header)
    spec["namespaces"] = sorted(spec["namespaces"])
    return spec


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path, help="Output path (default stdout)")
    args = parser.parse_args()
    payload = json.dumps(generate(), separators=(",", ":"), sort_keys=True)
    if args.output:
        args.output.write_text(payload + "\n", encoding="utf-8")
    else:
        print(payload)


if __name__ == "__main__":
    main()
