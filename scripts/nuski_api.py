#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Token-efficient CLI to query docs/nuski_api_spec.json."""

import argparse
import json
from pathlib import Path
import re
import sys

DEFAULT_SPEC = Path(__file__).resolve().parents[1] / "docs" / "nuski_api_spec.json"
DEFAULT_MAX_BYTES = 2048
COMPACT_MAX_BYTES = 1024
TRUNC_NOTE = "\n... (truncated; pass --full for complete output)"

CATEGORIES = (
    ("classes", "class"),
    ("structs", "struct"),
    ("enums", "enum"),
    ("functions", "function"),
    ("concepts", "concept"),
    ("aliases", "alias"),
)


def load_spec(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def all_types(spec: dict) -> dict[str, tuple[str, dict]]:
    result = {}
    for name, info in spec.get("classes", {}).items():
        result[name] = ("class", info)
    for name, info in spec.get("structs", {}).items():
        result[name] = ("struct", info)
    return result


def module_for_header(spec: dict, header: str) -> str:
    parts = header.split("/")
    if len(parts) >= 3 and parts[0] == "nuski":
        mod = spec.get("modules", {}).get(parts[1])
        if mod:
            return mod.get("target", f"Nuski::{parts[1]}")
        return f"Nuski::{parts[1]}"
    return "Nuski::core"


def strip_template_args(name: str) -> str:
    pos = name.find("<")
    return name[:pos].strip() if pos >= 0 else name.strip()


def namespace_prefixes(qual_name: str) -> list[str]:
    parts = qual_name.split("::")[:-1]
    return ["::".join(parts[:idx]) for idx in range(len(parts), 0, -1)]


def resolve_base_name(types: dict, owner_qual: str, base_raw: str):
    base = strip_template_args(base_raw)
    if base in types:
        return base
    for prefix in namespace_prefixes(owner_qual):
        cand = f"{prefix}::{base}"
        if cand in types:
            return cand
    suffix = f"::{base}"
    matches = [name for name in types if name.endswith(suffix)]
    return matches[0] if len(matches) == 1 else None


def collect_hierarchy(types: dict, root_qual: str) -> list[str]:
    order = []
    seen = set()
    stack = [root_qual]
    while stack:
        cur = stack.pop(0)
        if cur in seen or cur not in types:
            continue
        seen.add(cur)
        order.append(cur)
        for base in types[cur][1].get("bases", []):
            resolved = resolve_base_name(types, cur, base)
            if resolved and resolved not in seen:
                stack.append(resolved)
    return order


def collect_signals(spec: dict, qual_name: str) -> list[dict]:
    types = all_types(spec)
    out = []
    seen = set()
    for cur in collect_hierarchy(types, qual_name):
        for sig in types[cur][1].get("signals", []):
            if sig["name"] not in seen:
                seen.add(sig["name"])
                entry = {"name": sig["name"], "payload": sig["payload"], "declared_in": cur}
                out.append(entry)
    return out


def match_by_name(mapping: dict, query: str) -> tuple[list[str], list[str]]:
    exact = [query] if query in mapping else []
    suffix = f"::{query}"
    suffixed = sorted(name for name in mapping if name != query and name.endswith(suffix))
    return exact, suffixed


def find_top_level(spec: dict, query: str) -> list[tuple[str, str, dict]]:
    exact_hits = []
    suffix_hits = []
    for key, kind in CATEGORIES:
        table = spec.get(key, {})
        exact, suffixed = match_by_name(table, query)
        for name in exact:
            exact_hits.append((kind, name, table[name]))
        for name in suffixed:
            suffix_hits.append((kind, name, table[name]))
    return exact_hits if exact_hits else suffix_hits


def method_matches_name(sig: str, member_name: str) -> bool:
    pat = r"(?<![\w~])" + re.escape(member_name) + r"\s*\("
    return bool(re.search(pat, sig))


def match_member_in_info(owner_qual: str, cur: str, info: dict, member_name: str) -> list[dict]:
    hits = []
    for sig in info.get("signals", []):
        if sig["name"] == member_name:
            hits.append({"kind": "signal", "owner": owner_qual, "declared_in": cur,
                         "member": member_name, "item": sig})
    if not hits:
        for fld in info.get("fields", []):
            if fld["name"] == member_name:
                hits.append({"kind": "field", "owner": owner_qual, "declared_in": cur,
                             "member": member_name, "item": fld})
    methods = [m for m in info.get("methods", []) if method_matches_name(m, member_name)]
    if methods:
        hits.append({"kind": "method", "owner": owner_qual, "declared_in": cur,
                     "member": member_name, "item": methods})
    return hits


def find_member_on_type(types: dict, owner_qual: str, member_name: str) -> list[dict]:
    for cur in collect_hierarchy(types, owner_qual):
        hits = match_member_in_info(owner_qual, cur, types[cur][1], member_name)
        if hits:
            return hits
    return []


def find_member_matches(spec: dict, query: str) -> list[dict]:
    if "::" not in query:
        return []
    owner_q, member_name = query.rsplit("::", 1)
    types = all_types(spec)
    exact, suffixed = match_by_name(types, owner_q)
    owners = exact if exact else suffixed
    hits = []
    for owner_qual in owners:
        hits.extend(find_member_on_type(types, owner_qual, member_name))
    return hits


def matching_free_functions(spec: dict, type_qual: str, limit: int = 6) -> list[str]:
    short = type_qual.rsplit("::", 1)[-1]
    pat = re.compile(r"\b" + re.escape(short) + r"\b")
    matches = []
    for name, info in sorted(spec.get("functions", {}).items()):
        if any(pat.search(sig) for sig in info.get("overloads", [])):
            matches.append(name)
            if len(matches) >= limit:
                break
    return matches


def truncate_bytes(text: str, limit: int) -> str:
    raw = text.encode("utf-8")
    if len(raw) + 1 <= limit:
        return text
    note_len = len(TRUNC_NOTE.encode("utf-8")) + 1
    budget = max(0, limit - note_len)
    trimmed = raw[:budget].decode("utf-8", errors="ignore").rstrip("\n")
    last_nl = trimmed.rfind("\n")
    if last_nl > budget // 2:
        trimmed = trimmed[:last_nl]
    return trimmed + TRUNC_NOTE


def format_type_compact(spec: dict, kind: str, name: str, info: dict) -> str:
    target = module_for_header(spec, info["header"])
    bases = ", ".join(info.get("bases", []))
    sigs = ", ".join(f"{s['name']}<{s['payload']}>" for s in info.get("signals", []))
    sig_names = {s["name"] for s in info.get("signals", [])}
    flds = ", ".join(f["name"] for f in info.get("fields", []) if f["name"] not in sig_names)
    lines = [f"{kind} {name} | #include <{info['header']}> | {target}"]
    if bases:
        lines.append(f"  bases: {bases}")
    if sigs:
        lines.append(f"  signals: {sigs}")
    if flds:
        lines.append(f"  fields: {flds}")
    lines.append(f"  methods: {len(info.get('methods', []))}")
    return "\n".join(lines)


def append_section(lines: list[str], title: str, items: list[str]) -> None:
    if not items:
        return
    lines.append(f"  {title}:")
    for item in items:
        lines.append(f"    {item}")


def non_signal_fields(info: dict) -> list[dict]:
    sig_names = {s["name"] for s in info.get("signals", [])}
    return [f for f in info.get("fields", []) if f["name"] not in sig_names]


def format_type_lines(spec: dict, kind: str, name: str, info: dict) -> list[str]:
    target = module_for_header(spec, info["header"])
    lines = [f"{kind} {name}", f"  header: #include <{info['header']}>", f"  target: {target}"]
    if info.get("bases"):
        lines.append(f"  bases: {', '.join(info['bases'])}")
    append_section(lines, "fields", [f"{f['type']} {f['name']}" for f in non_signal_fields(info)])
    append_section(lines, "signals", [f"Signal<{s['payload']}> {s['name']}" for s in info.get("signals", [])])
    append_section(lines, "methods", list(info.get("methods", [])))
    free_fns = matching_free_functions(spec, name)
    if free_fns:
        lines.append(f"  related functions: {', '.join(free_fns)}")
    return lines


def format_other_symbol(spec: dict, kind: str, name: str, info: dict) -> str:
    target = module_for_header(spec, info["header"])
    lines = [f"{kind} {name}", f"  header: #include <{info['header']}>", f"  target: {target}"]
    if kind == "enum":
        lines.append(f"  values: {', '.join(info.get('values', []))}")
    elif kind == "function":
        for sig in info.get("overloads", []):
            lines.append(f"  {sig}")
    elif kind == "concept":
        lines.append(f"  {info.get('declaration', '')}")
    elif kind == "alias":
        prefix = f"{info['template']} " if info.get("template") else ""
        lines.append(f"  {prefix}using {name.rsplit('::', 1)[-1]} = {info.get('target', '')}")
    return "\n".join(lines)


def format_top_hit(spec: dict, kind: str, name: str, info: dict, compact: bool) -> str:
    if kind in ("class", "struct"):
        if compact:
            return format_type_compact(spec, kind, name, info)
        return "\n".join(format_type_lines(spec, kind, name, info))
    return format_other_symbol(spec, kind, name, info)


def format_member_hit(spec: dict, hit: dict) -> str:
    types = all_types(spec)
    owner_info = types[hit["owner"]][1]
    decl_info = types[hit["declared_in"]][1]
    target = module_for_header(spec, owner_info["header"])
    inherited = "" if hit["owner"] == hit["declared_in"] else f" (inherited from {hit['declared_in']})"
    lines = [
        f"{hit['kind']} {hit['owner']}::{hit['member']}" + inherited,
        f"  header: #include <{owner_info['header']}> (declared in <{decl_info['header']}>)",
        f"  target: {target}",
    ]
    if hit["kind"] == "signal":
        lines.append(f"  type: Signal<{hit['item']['payload']}>")
    elif hit["kind"] == "field":
        lines.append(f"  type: {hit['item']['type']}")
    else:
        for sig in hit["item"]:
            lines.append(f"  {sig}")
    return "\n".join(lines)


def handle_symbol(spec: dict, query: str, compact: bool, as_json: bool) -> tuple[int, str]:
    top_hits = find_top_level(spec, query)
    if top_hits:
        if as_json:
            payload = [
                {"kind": k, "name": n, "target": module_for_header(spec, i["header"]), **i}
                for k, n, i in top_hits
            ]
            return 0, json.dumps(payload, indent=2, sort_keys=True)
        return 0, "\n\n".join(format_top_hit(spec, k, n, i, compact) for k, n, i in top_hits)
    member_hits = find_member_matches(spec, query)
    if member_hits:
        if as_json:
            return 0, json.dumps(member_hits, indent=2, sort_keys=True)
        return 0, "\n\n".join(format_member_hit(spec, h) for h in member_hits)
    return 1, f"Symbol not found: {query}"


def collect_module_symbols(spec: dict, headers: set[str]) -> dict[str, list[str]]:
    grouped: dict[str, list[str]] = {}
    for key, _ in CATEGORIES:
        names = sorted(n for n, info in spec.get(key, {}).items() if info.get("header") in headers)
        if names:
            grouped[key] = names
    return grouped


def handle_module(spec: dict, raw_mod: str, compact: bool, as_json: bool) -> tuple[int, str]:
    mod_name = raw_mod.removeprefix("Nuski::").strip()
    mod = spec.get("modules", {}).get(mod_name)
    if not mod:
        known = ", ".join(sorted(spec.get("modules", {})))
        return 1, f"Unknown module: {raw_mod} (available: {known})"
    grouped = collect_module_symbols(spec, set(mod["headers"]))
    if as_json:
        payload = {"module": mod_name, "target": mod["target"], "headers": mod["headers"], **grouped}
        return 0, json.dumps(payload, indent=2, sort_keys=True)
    lines = [f"module {mod_name} ({mod['target']})", f"  headers ({len(mod['headers'])}): {', '.join(mod['headers'])}"]
    for key, names in grouped.items():
        if compact:
            lines.append(f"  {key} ({len(names)}): {', '.join(n.rsplit('::', 1)[-1] for n in names)}")
        else:
            lines.append(f"  {key} ({len(names)}): {', '.join(names)}")
    return 0, "\n".join(lines)


def search_members_in_type(name: str, info: dict, needle: str, hits: list[dict]) -> None:
    for sig in info.get("signals", []):
        if needle in sig["name"].lower():
            hits.append({"kind": "signal", "name": f"{name}::{sig['name']}", "header": info["header"]})
    for fld in info.get("fields", []):
        if needle in fld["name"].lower():
            hits.append({"kind": "field", "name": f"{name}::{fld['name']}", "header": info["header"]})
    for method in info.get("methods", []):
        if needle in method.lower():
            hits.append({"kind": "method", "name": f"{name}::{method}", "header": info["header"]})


def collect_search_hits(spec: dict, query: str) -> list[dict]:
    needle = query.lower()
    hits = []
    for key, kind in CATEGORIES:
        for name, info in sorted(spec.get(key, {}).items()):
            if needle in name.lower():
                hits.append({"kind": kind, "name": name, "header": info["header"]})
            if kind in ("class", "struct"):
                search_members_in_type(name, info, needle, hits)
    return hits


def handle_search(spec: dict, query: str, compact: bool, as_json: bool) -> tuple[int, str]:
    hits = collect_search_hits(spec, query)
    if not hits:
        return 1, f"No matches for: {query}"
    if as_json:
        return 0, json.dumps(hits, indent=2, sort_keys=True)
    lines = [f"search '{query}' ({len(hits)} matches):"]
    for hit in hits:
        if compact:
            lines.append(f"  [{hit['kind']}] {hit['name']}")
        else:
            target = module_for_header(spec, hit["header"])
            lines.append(f"  [{hit['kind']}] {hit['name']} ({hit['header']}, {target})")
    return 0, "\n".join(lines)


def handle_all_signals(spec: dict, as_json: bool) -> tuple[int, str]:
    types = all_types(spec)
    rows = []
    for name in sorted(types):
        sigs = types[name][1].get("signals", [])
        if sigs:
            rows.append({"type": name, "header": types[name][1]["header"], "signals": sigs})
    if as_json:
        return 0, json.dumps(rows, indent=2, sort_keys=True)
    lines = [f"types with signals ({len(rows)}):"]
    for row in rows:
        desc = ", ".join(f"{s['name']}<{s['payload']}>" for s in row["signals"])
        lines.append(f"  {row['type']}: {desc}")
    return 0, "\n".join(lines)


def format_signal_results(results: list[dict]) -> str:
    lines = []
    for res in results:
        lines.append(f"signals on {res['type']} (#include <{res['header']}>, {res['target']}):")
        for sig in res["signals"]:
            origin = "" if sig["declared_in"] == res["type"] else f" [from {sig['declared_in']}]"
            lines.append(f"  Signal<{sig['payload']}> {sig['name']}{origin}")
        if not res["signals"]:
            lines.append("  (none)")
    return "\n".join(lines)


def handle_signals(spec: dict, query: str, as_json: bool) -> tuple[int, str]:
    if query in ("*", "all"):
        return handle_all_signals(spec, as_json)
    types = all_types(spec)
    exact, suffixed = match_by_name(types, query)
    matches = exact if exact else suffixed
    if not matches:
        return 1, f"Type not found for signals: {query}"
    results = [
        {
            "type": name,
            "header": types[name][1]["header"],
            "target": module_for_header(spec, types[name][1]["header"]),
            "signals": collect_signals(spec, name),
        }
        for name in matches
    ]
    if as_json:
        return 0, json.dumps(results, indent=2, sort_keys=True)
    return 0, format_signal_results(results)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--symbol", help="Look up a type, function, enum, concept, alias, or Type::member")
    group.add_argument("--module", help="List symbols in a Nuski module (e.g. ui or Nuski::ui)")
    group.add_argument("--search", help="Case-insensitive substring search across symbols and members")
    group.add_argument("--signals", help="List signals on a type (including inherited) or 'all'")
    parser.add_argument("--compact", action="store_true", help="Shorter summary formatting")
    parser.add_argument("--json", action="store_true", help="Emit JSON output")
    parser.add_argument("--full", action="store_true", help="Disable default 2 KiB output cap")
    parser.add_argument("--spec", type=Path, default=DEFAULT_SPEC, help="Path to nuski_api_spec.json")
    return parser


def run_query(args, spec: dict) -> tuple[int, str]:
    if args.symbol:
        return handle_symbol(spec, args.symbol, args.compact, args.json)
    if args.module:
        return handle_module(spec, args.module, args.compact, args.json)
    if args.search:
        return handle_search(spec, args.search, args.compact, args.json)
    return handle_signals(spec, args.signals, args.json)


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)
    if not args.spec.exists():
        print(f"Missing API spec: {args.spec}", file=sys.stderr)
        return 2
    spec = load_spec(args.spec)
    code, output = run_query(args, spec)
    if code != 0:
        print(output, file=sys.stderr)
        return code
    if not args.json and not args.full:
        limit = COMPACT_MAX_BYTES if args.compact else DEFAULT_MAX_BYTES
        output = truncate_bytes(output, limit)
    print(output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
