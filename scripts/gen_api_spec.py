#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Summarize Nuski public C++20 declarations via a pure-Python token scanner."""

import argparse
import json
from pathlib import Path
import re

INCLUDE = Path(__file__).resolve().parents[1] / "include"

TOKEN_RE = re.compile(
    r"/\*[\s\S]*?\*/"
    r"|//[^\n]*"
    r'|R"([^()\s\\]{0,16})\([\s\S]*?\)\1"'
    r"|^[ \t]*#(?:[^\n\\]|\\.)*(?:\\\n(?:[^\n\\]|\\.)*)*"
    r'|"(?:\\.|[^"\\])*"'
    r"|'(?:\\.|[^'\\])*'"
    r"|::|\.\.\.|<=>|->\*|->|<<=|>>=|<<|>>|<=|>=|==|!=|&&|\|\||\+\+|--|[+\-*/%&|^]="
    r"|[A-Za-z_]\w*"
    r"|(?:0[xXbB][0-9A-Fa-f']+|(?:\d[\d']*\.(?:\d[\d']*)?|\.\d[\d']*)(?:[eE][+-]?\d[\d']*)?"
    r"|\d[\d']*(?:[eE][+-]?\d[\d']*)?)[uUlLfF]*"
    r"|[{}()\[\]<>;:,=.+\-*/%&|^~!?]",
    re.MULTILINE,
)

ACCESS_KEYWORDS = {"public", "protected", "private"}
TYPE_KEYWORDS = {"namespace", "class", "struct", "union", "enum"}
PAREN_ATTRS = {"alignas", "NUSKI_DEPRECATED"}
SKIP_PARENS_AFTER = PAREN_ATTRS | {"decltype", "noexcept", "requires"}
KEYWORD_BEFORE_PAREN = {
    "requires", "return", "if", "while", "for", "switch", "catch", "co_await",
    "sizeof", "alignof", "typeid", "noexcept", "decltype",
}
NO_SPACE_BEFORE = {")", "]", ",", ";", ".", "->", "...", "::", ">", ">>"}
NO_SPACE_AFTER = {"(", "[", ".", "->", "::", "~", "!", "<"}
SIGNAL_RE = re.compile(r"^(?:(?:nuski::)?Signal)<(.*)>$")
NON_FIELD_SPECS = {"static", "constexpr", "consteval", "constinit", "typedef", "friend", "using"}
SKIP_PREFIX_SPECS = {"mutable", "inline", "thread_local"}
DEPTH_DELTAS = {"(": (0, 1), ")": (0, -1), "[": (1, 1), "]": (1, -1), "{": (2, 1), "}": (2, -1)}
SPACE_BEFORE_PTR = {"=", "==", "!=", "&&", "||", "requires", "return", ",", ":", "?", ")"}


def is_ident(tok: str) -> bool:
    return bool(tok) and (tok[0].isalpha() or tok[0] == "_")


def is_detail_scope(scope: str) -> bool:
    for part in scope.split("::"):
        if part == "detail" or part.endswith("_detail"):
            return True
    return False


def tokenize(text: str) -> list[str]:
    tokens = []
    for match in TOKEN_RE.finditer(text):
        tok = match.group()
        if not tok.lstrip().startswith(("//", "/*", "#")):
            tokens.append(tok)
    return tokens


def step_depth(depths: list[int], tok: str) -> bool:
    delta = DEPTH_DELTAS.get(tok)
    if delta is None:
        return False
    depths[delta[0]] = max(0, depths[delta[0]] + delta[1])
    return True


def find_matching(tokens: list[str], start: int, open_tok: str, close_tok: str) -> int:
    depth = 0
    for idx in range(start, len(tokens)):
        if tokens[idx] == open_tok:
            depth += 1
        elif tokens[idx] == close_tok:
            depth -= 1
            if depth == 0:
                return idx
    return len(tokens) - 1


def find_angle_end(tokens: list[str], start: int) -> int:
    depths = [0, 0, 0]
    angle = 0
    for idx in range(start, len(tokens)):
        tok = tokens[idx]
        if step_depth(depths, tok) or any(depths):
            continue
        if tok == "<":
            angle += 1
        elif tok in (">", ">>"):
            angle = step_angle(angle, tok)
            if angle == 0:
                return idx
        elif tok in (";", "{", "}"):
            return start
    return len(tokens) - 1


def is_attr_start(tokens: list[str], idx: int) -> bool:
    return idx + 1 < len(tokens) and tokens[idx] == "[" and tokens[idx + 1] == "["


def is_paren_attr_start(tokens: list[str], idx: int) -> bool:
    return idx + 1 < len(tokens) and tokens[idx] in PAREN_ATTRS and tokens[idx + 1] == "("


def skip_attrs(tokens: list[str], idx: int) -> int:
    while idx < len(tokens):
        if is_attr_start(tokens, idx):
            idx = find_matching(tokens, idx, "[", "]") + 1
        elif is_paren_attr_start(tokens, idx):
            idx = find_matching(tokens, idx + 1, "(", ")") + 1
        else:
            break
    return idx


def skip_constraint_id(tokens: list[str], idx: int) -> int:
    n = len(tokens)
    while idx < n:
        if tokens[idx] == "::":
            idx += 1
        elif is_ident(tokens[idx]):
            idx += 1
            if idx < n and tokens[idx] == "<":
                idx = find_angle_end(tokens, idx) + 1
            if idx >= n or tokens[idx] != "::":
                break
        else:
            break
    return idx


def skip_requires_expr(tokens: list[str], idx: int) -> int:
    n = len(tokens)
    idx += 1
    if idx < n and tokens[idx] == "(":
        idx = find_matching(tokens, idx, "(", ")") + 1
    if idx < n and tokens[idx] == "{":
        idx = find_matching(tokens, idx, "{", "}") + 1
    return idx


def skip_constraint_primary(tokens: list[str], idx: int) -> int:
    n = len(tokens)
    if idx < n and tokens[idx] == "!":
        idx += 1
    if idx >= n:
        return idx
    if tokens[idx] == "(":
        return find_matching(tokens, idx, "(", ")") + 1
    if tokens[idx] == "requires":
        return skip_requires_expr(tokens, idx)
    return skip_constraint_id(tokens, idx)


def skip_requires_clause(tokens: list[str], idx: int) -> int:
    n = len(tokens)
    while idx < n:
        nxt = skip_constraint_primary(tokens, idx)
        if nxt == idx:
            break
        idx = nxt
        if idx < n and tokens[idx] in ("&&", "||"):
            idx += 1
        else:
            break
    return idx


def skip_template_prefix(tokens: list[str], idx: int) -> int:
    n = len(tokens)
    idx = skip_attrs(tokens, idx)
    while idx < n and tokens[idx] == "template":
        idx += 1
        if idx < n and tokens[idx] == "<":
            idx = find_angle_end(tokens, idx) + 1
        idx = skip_attrs(tokens, idx)
        if idx < n and tokens[idx] == "requires":
            idx = skip_requires_clause(tokens, idx + 1)
            idx = skip_attrs(tokens, idx)
    return idx


def skip_operator_name(tokens: list[str], idx: int) -> int:
    n = len(tokens)
    idx += 1
    if idx >= n or is_ident(tokens[idx]):
        return idx
    if idx + 1 < n and (tokens[idx], tokens[idx + 1]) in (("(", ")"), ("[", "]"), ("<", "<"), (">", ">")):
        return idx + 2
    return idx + 1


def step_func_scan(tokens: list[str], idx: int) -> int:
    tok = tokens[idx]
    if is_attr_start(tokens, idx):
        return skip_attrs(tokens, idx)
    if tok in SKIP_PARENS_AFTER and idx + 1 < len(tokens) and tokens[idx + 1] == "(":
        return find_matching(tokens, idx + 1, "(", ")") + 1
    if tok == "operator":
        return skip_operator_name(tokens, idx)
    if tok == "<":
        return find_angle_end(tokens, idx) + 1
    return idx + 1


def find_func_param_open(tokens: list[str]) -> int:
    idx = skip_template_prefix(tokens, 0)
    n = len(tokens)
    while idx < n:
        tok = tokens[idx]
        if tok in ("=", "{", ","):
            return -1
        if tok == "(":
            return -1 if (idx + 1 < n and tokens[idx + 1] == "*") else idx
        idx = step_func_scan(tokens, idx)
    return -1


def has_type_keyword(tokens: list[str]) -> bool:
    idx = skip_template_prefix(tokens, 0)
    n = len(tokens)
    while idx < n and tokens[idx] in ("inline", "export"):
        idx = skip_attrs(tokens, idx + 1)
    if idx >= n or tokens[idx] not in TYPE_KEYWORDS:
        return False
    return "=" not in tokens[idx:]


def is_extern_c(tokens: list[str]) -> bool:
    return len(tokens) == 2 and tokens[0] == "extern" and tokens[1].startswith('"')


def find_prev_matching_paren(head: list[str]) -> int:
    depth = 0
    for idx in range(len(head) - 1, -1, -1):
        if head[idx] == ")":
            depth += 1
        elif head[idx] == "(":
            depth -= 1
            if depth == 0:
                return idx
    return -1


def is_requires_expr_brace(head: list[str]) -> bool:
    if not head:
        return False
    if head[-1] == "requires":
        return True
    if head[-1] != ")":
        return False
    open_idx = find_prev_matching_paren(head)
    return open_idx > 0 and head[open_idx - 1] == "requires"


def find_ctor_colon(tokens: list[str], start: int) -> int:
    depths = [0, 0, 0]
    angle = 0
    for idx in range(start, len(tokens)):
        tok = tokens[idx]
        if step_depth(depths, tok) or any(depths):
            continue
        if tok == "<":
            angle += 1
        elif tok == ">":
            angle = max(0, angle - 1)
        elif tok == ":" and angle == 0:
            return idx
    return -1


def is_ctor_init_brace(head: list[str]) -> bool:
    if not head or has_type_keyword(head):
        return False
    paren_idx = find_func_param_open(head)
    if paren_idx < 0:
        return False
    close_idx = find_matching(head, paren_idx, "(", ")")
    if find_ctor_colon(head, close_idx + 1) < 0:
        return False
    return head[-1] not in (")", "}")


def is_body_brace(head: list[str]) -> bool:
    if not head or is_requires_expr_brace(head) or is_ctor_init_brace(head):
        return False
    if has_type_keyword(head) or is_extern_c(head):
        return True
    return find_func_param_open(head) >= 0


def skip_to_semicolon(tokens: list[str], idx: int) -> int:
    closers = {"{": "}", "(": ")", "[": "]"}
    n = len(tokens)
    while idx < n:
        tok = tokens[idx]
        if tok == ";":
            return idx + 1
        if tok in closers:
            idx = find_matching(tokens, idx, tok, closers[tok]) + 1
        else:
            idx += 1
    return n


def advance_after_body(tokens: list[str], idx: int, head: list[str]) -> int:
    if idx >= len(tokens):
        return idx
    if tokens[idx] == ";":
        return idx + 1
    if has_type_keyword(head) and "namespace" not in head:
        return skip_to_semicolon(tokens, idx)
    return idx


def is_access_label(tokens: list[str], idx: int) -> bool:
    return idx + 1 < len(tokens) and tokens[idx] in ACCESS_KEYWORDS and tokens[idx + 1] == ":"


PAIR_CLOSE = {"(": ")", "[": "]"}


def consume_balanced(tokens: list[str], idx: int, head: list[str]) -> int:
    tok = tokens[idx]
    end = find_matching(tokens, idx, tok, PAIR_CLOSE[tok])
    head.extend(tokens[idx:end + 1])
    return end + 1


def iter_statements(tokens: list[str]):
    head: list[str] = []
    idx = 0
    n = len(tokens)
    while idx < n:
        tok = tokens[idx]
        if tok == ";":
            if head:
                yield head, None
                head = []
            idx += 1
        elif not head and is_access_label(tokens, idx):
            yield [tok, ":"], None
            idx += 2
        elif tok in PAIR_CLOSE:
            idx = consume_balanced(tokens, idx, head)
        elif tok == "{":
            end = find_matching(tokens, idx, "{", "}")
            if is_body_brace(head):
                yield head, tokens[idx + 1:end]
                idx = advance_after_body(tokens, end + 1, head)
                head = []
            else:
                head.extend(tokens[idx:end + 1])
                idx = end + 1
        else:
            head.append(tok)
            idx += 1


def attaches_to_prev(prev: str, extra: set[str]) -> bool:
    return prev not in KEYWORD_BEFORE_PAREN and (is_ident(prev) or prev in extra)


def needs_bracket_space(prev: str, curr: str, nxt: str) -> bool:
    if curr == "[":
        return nxt == "[" or not (is_ident(prev) or prev in ("]", ">", "*", "&"))
    if curr == "<":
        return not attaches_to_prev(prev, {">", "operator"})
    return not attaches_to_prev(prev, {">", ")", "]"})


def needs_space(prev: str, curr: str, nxt: str) -> bool:
    if prev in NO_SPACE_AFTER or curr in NO_SPACE_BEFORE:
        return False
    if (prev, curr) in (("[", "["), ("]", "]"), ("{", "}"), ("<", "<"), (">", ">")):
        return False
    if prev == "operator":
        return is_ident(curr)
    if curr in ("*", "&", "&&"):
        return prev in SPACE_BEFORE_PTR
    if curr in ("[", "<", "("):
        return needs_bracket_space(prev, curr, nxt)
    return True


def format_tokens(tokens: list[str]) -> str:
    if not tokens:
        return ""
    out = [tokens[0]]
    n = len(tokens)
    for idx in range(1, n):
        nxt = tokens[idx + 1] if idx + 1 < n else ""
        if needs_space(tokens[idx - 1], tokens[idx], nxt):
            out.append(" ")
        out.append(tokens[idx])
    return "".join(out)


def split_track_token(state: dict, tok: str, sep: str, allow_angles: bool) -> bool:
    if step_depth(state["depths"], tok) or any(state["depths"]):
        return False
    if tok == sep and state["angle"] == 0:
        state["initializer"] = False
        return True
    if tok == "=" and state["angle"] == 0:
        state["initializer"] = True
    elif allow_angles and not state["initializer"]:
        state["angle"] = step_angle(state["angle"], tok)
    return False


def split_top_level(tokens: list[str], sep: str = ",", allow_angles: bool = True) -> list[list[str]]:
    parts: list[list[str]] = []
    cur: list[str] = []
    state = {"depths": [0, 0, 0], "angle": 0, "initializer": False}
    for tok in tokens:
        if split_track_token(state, tok, sep, allow_angles):
            parts.append(cur)
            cur = []
        else:
            cur.append(tok)
    if cur:
        parts.append(cur)
    return parts


def retained_attributes(tokens: list[str]) -> list[str]:
    """Remove only deprecated from a possibly shared [[...]] block."""
    if "deprecated" not in tokens:
        return tokens
    attrs = split_top_level(tokens[2:-2], allow_angles=False)
    remaining = [attr for attr in attrs if attr[:1] != ["deprecated"]]
    if len(remaining) == len(attrs):
        return tokens
    kept = []
    for attr in remaining:
        if kept:
            kept.append(",")
        kept.extend(attr)
    return ["[", "[", *kept, "]", "]"] if kept else []


def strip_deprecation(head: list[str]) -> tuple[list[str], bool]:
    """Inspect the declaration itself, skipping parameter lists and template arguments."""
    if "deprecated" not in head and "NUSKI_DEPRECATED" not in head:
        return head, False
    clean = []
    idx = 0
    while idx < len(head) and head[idx] not in ("=", ":"):
        if is_attr_start(head, idx):
            end = find_matching(head, idx, "[", "]") + 1
            clean.extend(retained_attributes(head[idx:end]))
        elif head[idx] == "NUSKI_DEPRECATED" and is_paren_attr_start(head, idx):
            end = find_matching(head, idx + 1, "(", ")") + 1
        else:
            end = (find_matching(head, idx, "(", ")") + 1
                   if head[idx] == "(" else step_func_scan(head, idx))
            clean.extend(head[idx:end])
        idx = end
    clean.extend(head[idx:])
    return clean, clean != head


def parse_bases(tokens: list[str], kind: str) -> list[str]:
    bases = []
    for clause in split_top_level(tokens, ","):
        access = "public" if kind == "struct" else "private"
        idx = 0
        while idx < len(clause) and clause[idx] in (ACCESS_KEYWORDS | {"virtual"}):
            if clause[idx] in ACCESS_KEYWORDS:
                access = clause[idx]
            idx += 1
        if access == "public" and idx < len(clause):
            bases.append(format_tokens(clause[idx:]))
    return bases


def read_qualified_name(tokens: list[str], idx: int) -> tuple[str, int]:
    n = len(tokens)
    if idx >= n or not is_ident(tokens[idx]):
        return "", idx
    parts = [tokens[idx]]
    idx += 1
    while idx + 1 < n and tokens[idx] == "::" and is_ident(tokens[idx + 1]):
        parts.append(tokens[idx + 1])
        idx += 2
    return "::".join(parts), idx


def skip_type_prefix(head: list[str]) -> int:
    idx = skip_template_prefix(head, 0)
    while idx < len(head) and head[idx] in ("inline", "export"):
        idx = skip_attrs(head, idx + 1)
    return idx


def parse_type_bases_tail(head: list[str], idx: int, kind: str) -> list[str]:
    if idx < len(head) and head[idx] == "final":
        idx += 1
    if idx < len(head) and head[idx] == ":":
        return parse_bases(head[idx + 1:], kind)
    return []


def parse_type_header(head: list[str]):
    idx = skip_type_prefix(head)
    n = len(head)
    if idx >= n or head[idx] not in TYPE_KEYWORDS:
        return None
    kind = head[idx]
    idx = skip_attrs(head, idx + 1)
    if kind == "enum" and idx < n and head[idx] in ("class", "struct"):
        idx = skip_attrs(head, idx + 1)
    name, idx = read_qualified_name(head, idx)
    if not name or (idx < n and head[idx] == "<"):
        return None
    return kind, name, parse_type_bases_tail(head, idx, kind)


def parse_enum_values(body: list[str]) -> list[str]:
    values = []
    for entry in split_top_level(body, ",", allow_angles=False):
        if entry and is_ident(entry[0]):
            values.append(entry[0])
    return values


def parse_concept(head: list[str]):
    idx = skip_template_prefix(head, 0)
    if idx + 1 >= len(head) or head[idx] != "concept" or not is_ident(head[idx + 1]):
        return None
    return head[idx + 1], format_tokens(head)


def parse_alias(head: list[str]):
    idx = skip_template_prefix(head, 0)
    if idx + 2 >= len(head) or head[idx] != "using":
        return None
    if not is_ident(head[idx + 1]) or head[idx + 2] != "=":
        return None
    tmpl = format_tokens(head[:idx]) if idx > 0 else ""
    return head[idx + 1], format_tokens(head[idx + 3:]), tmpl


def step_angle(angle: int, tok: str) -> int:
    if tok == "<":
        return angle + 1
    if tok == ">":
        return max(0, angle - 1)
    if tok == ">>":
        return max(0, angle - 2)
    return angle


def strip_field_initializer(chunk: list[str]) -> list[str]:
    depths = [0, 0, 0]
    angle = 0
    for idx, tok in enumerate(chunk):
        if not any(depths) and angle == 0 and tok in ("=", ":", "{"):
            return chunk[:idx]
        if step_depth(depths, tok) or any(depths):
            continue
        angle = step_angle(angle, tok)
    return chunk


def parse_fn_ptr_field(clean: list[str]):
    for idx, tok in enumerate(clean):
        if tok == "(" and idx + 2 < len(clean) and clean[idx + 1] == "*" and is_ident(clean[idx + 2]):
            type_toks = clean[:idx + 2] + clean[idx + 3:]
            return format_tokens(type_toks), clean[idx + 2]
    return None


def split_array_suffix(clean: list[str]) -> tuple[list[str], list[str]]:
    suffix: list[str] = []
    while len(clean) >= 2 and clean[-1] == "]":
        depth = 0
        pos = len(clean) - 1
        while pos >= 0:
            if clean[pos] == "]":
                depth += 1
            elif clean[pos] == "[":
                depth -= 1
                if depth == 0:
                    break
            pos -= 1
        suffix = clean[pos:] + suffix
        clean = clean[:pos]
    return clean, suffix


def split_ptr_prefix(tokens: list[str]) -> tuple[list[str], list[str]]:
    cut = len(tokens)
    while cut > 0:
        if tokens[cut - 1] in ("*", "&", "&&"):
            cut -= 1
        elif tokens[cut - 1] in ("const", "volatile") and cut >= 2 and tokens[cut - 2] == "*":
            cut -= 1
        else:
            break
    return tokens[:cut], tokens[cut:]


def parse_first_declarator(chunk: list[str]):
    clean = strip_field_initializer(chunk)
    fn_ptr = parse_fn_ptr_field(clean)
    if fn_ptr:
        return [], fn_ptr[0], fn_ptr[1]
    clean, arr = split_array_suffix(clean)
    if len(clean) < 2 or not is_ident(clean[-1]):
        return None
    name = clean[-1]
    base, ptr = split_ptr_prefix(clean[:-1])
    if not base:
        return None
    return base, format_tokens(base + ptr + arr), name


def parse_next_declarator(chunk: list[str], base: list[str]):
    clean = strip_field_initializer(chunk)
    clean, arr = split_array_suffix(clean)
    if not clean or not is_ident(clean[-1]):
        return None
    _, ptr = split_ptr_prefix(clean[:-1])
    return format_tokens(base + ptr + arr), clean[-1]


def has_disallowed_field_spec(head: list[str], idx: int) -> bool:
    if idx >= len(head) or head[idx] in NON_FIELD_SPECS:
        return True
    prefix = head[:min(idx + 3, len(head))]
    return bool(set(prefix) & {"static", "typedef", "friend"})


def parse_fields(head: list[str]) -> list[dict]:
    idx = skip_attrs(head, 0)
    while idx < len(head) and head[idx] in SKIP_PREFIX_SPECS:
        idx = skip_attrs(head, idx + 1)
    if has_disallowed_field_spec(head, idx):
        return []
    chunks = split_top_level(head[idx:], ",")
    first = parse_first_declarator(chunks[0]) if chunks else None
    if not first:
        return []
    base, ftype, name = first
    fields = [{"name": name, "type": ftype}]
    for chunk in chunks[1:]:
        parsed = parse_next_declarator(chunk, base)
        if parsed:
            fields.append({"name": parsed[1], "type": parsed[0]})
    return fields


def extract_signal_payload(ftype: str):
    match = SIGNAL_RE.match(ftype)
    return match.group(1).strip() if match else None


def clean_method_signature(head: list[str]):
    idx = skip_template_prefix(head, 0)
    if idx >= len(head) or head[idx] in ("using", "friend", "static_assert", "typedef"):
        return None
    paren_idx = find_func_param_open(head)
    if paren_idx < 0 or "friend" in head[:paren_idx]:
        return None
    close_idx = find_matching(head, paren_idx, "(", ")")
    colon = find_ctor_colon(head, close_idx + 1)
    return format_tokens(head[:colon] if colon >= 0 else head)


def find_operator_token(head: list[str], start: int, end: int) -> int:
    for idx in range(end - 1, start - 1, -1):
        if head[idx] == "operator":
            return idx
    return -1


def extract_operator_free_name(head: list[str], op_idx: int, paren_idx: int):
    if op_idx > 0 and head[op_idx - 1] == "::":
        return None
    return format_tokens(head[op_idx:paren_idx])


def extract_free_func_name(head: list[str], start: int, paren_idx: int):
    op_idx = find_operator_token(head, start, paren_idx)
    if op_idx >= 0:
        return extract_operator_free_name(head, op_idx, paren_idx)
    name_idx = paren_idx - 1
    if name_idx <= start or not is_ident(head[name_idx]) or head[name_idx - 1] == "::":
        return None
    spec_start = skip_attrs(head, start)
    while spec_start < name_idx and head[spec_start] == "explicit":
        spec_start = skip_attrs(head, spec_start + 1)
    return head[name_idx] if name_idx > spec_start else None


def parse_free_function(head: list[str]):
    start = skip_template_prefix(head, 0)
    if start >= len(head) or head[start] in ("static_assert", "using", "typedef", "friend"):
        return None
    paren_idx = find_func_param_open(head)
    if paren_idx < 0 or "friend" in head[:paren_idx]:
        return None
    name = extract_free_func_name(head, start, paren_idx)
    return (name, format_tokens(head)) if name else None


def add_alias(spec: dict, scope: str, parsed, header: str, deprecated: bool) -> None:
    name, target, tmpl = parsed
    full = "::".join(filter(None, (scope, name)))
    entry = {"header": header, "target": target}
    if tmpl:
        entry["template"] = tmpl
    if deprecated:
        entry["deprecated"] = True
    spec["aliases"][full] = entry


def add_function(spec: dict, scope: str, parsed, header: str, deprecated: bool) -> None:
    name, sig = parsed
    full = "::".join(filter(None, (scope, name)))
    entry = spec["functions"].setdefault(full, {"header": header, "overloads": []})
    if sig not in entry["overloads"]:
        entry["overloads"].append(sig)
    if deprecated:
        entry.setdefault("overloadMetadata", {})[sig] = {"deprecated": True}


def record_class_fields(item: dict, head: list[str]) -> None:
    for field in parse_fields(head):
        item["fields"].append(field)
        payload = extract_signal_payload(field["type"])
        if payload is not None:
            item["signals"].append({"name": field["name"], "payload": payload})


def record_class_member(spec: dict, scope: str, item: dict, head: list[str], body,
                        header: str, include_detail: bool) -> None:
    head, deprecated = strip_deprecation(head)
    parsed_type = parse_type_header(head) if body is not None else None
    if parsed_type:
        record_type(spec, scope, *parsed_type, body, header, include_detail, deprecated)
        return
    if body is None and has_type_keyword(head):
        return
    alias = parse_alias(head)
    if alias:
        add_alias(spec, scope, alias, header, deprecated)
        return
    sig = clean_method_signature(head)
    if sig:
        item["methods"].append(sig)
        # Keep signatures as strings and deprecate only the affected overload.
        if deprecated:
            item.setdefault("methodMetadata", {})[sig] = {"deprecated": True}
    elif body is None:
        record_class_fields(item, head)


def scan_class_body(spec: dict, scope: str, item: dict, tokens: list[str],
                    header: str, public: bool, include_detail: bool) -> None:
    for head, body in iter_statements(tokens):
        if len(head) == 2 and head[1] == ":" and head[0] in ACCESS_KEYWORDS:
            public = head[0] == "public"
            continue
        if public:
            record_class_member(spec, scope, item, head, body, header, include_detail)


def record_type(spec: dict, scope: str, kind: str, name: str, bases: list[str], body: list[str],
                header: str, include_detail: bool, deprecated: bool) -> None:
    full = "::".join(filter(None, (scope, name)))
    if kind == "namespace":
        if not include_detail and is_detail_scope(full):
            return
        spec["namespaces"].add(full)
        scan_namespace_body(spec, full, body, header, include_detail)
        return
    if kind == "enum":
        item = {"header": header, "values": parse_enum_values(body)}
        spec["enums"][full] = item
    elif kind in ("class", "struct"):
        key = "classes" if kind == "class" else "structs"
        item = {"header": header, "bases": bases, "fields": [], "signals": [], "methods": []}
        spec[key][full] = item
        scan_class_body(spec, full, item, body, header, kind == "struct", include_detail)
    else:
        return
    if deprecated:
        item["deprecated"] = True


def handle_namespace_body_stmt(spec: dict, scope: str, head: list[str], body: list[str],
                               header: str, include_detail: bool) -> None:
    if is_extern_c(head):
        scan_namespace_body(spec, scope, body, header, include_detail)
        return
    head, deprecated = strip_deprecation(head)
    parsed_type = parse_type_header(head)
    if parsed_type:
        record_type(spec, scope, *parsed_type, body, header, include_detail, deprecated)
        return
    fn = parse_free_function(head)
    if fn:
        add_function(spec, scope, fn, header, deprecated)


def handle_namespace_decl_stmt(spec: dict, scope: str, head: list[str], header: str) -> None:
    head, deprecated = strip_deprecation(head)
    if has_type_keyword(head):
        return
    concept = parse_concept(head)
    if concept:
        full = "::".join(filter(None, (scope, concept[0])))
        spec["concepts"][full] = {"header": header, "declaration": concept[1]}
        return
    alias = parse_alias(head)
    if alias:
        add_alias(spec, scope, alias, header, deprecated)
        return
    fn = parse_free_function(head)
    if fn:
        add_function(spec, scope, fn, header, deprecated)


def scan_namespace_body(spec: dict, scope: str, tokens: list[str], header: str, include_detail: bool) -> None:
    for head, body in iter_statements(tokens):
        if body is not None:
            handle_namespace_body_stmt(spec, scope, head, body, header, include_detail)
        else:
            handle_namespace_decl_stmt(spec, scope, head, header)


def new_spec() -> dict:
    return {
        "namespaces": set(),
        "modules": {},
        "classes": {},
        "structs": {},
        "enums": {},
        "functions": {},
        "concepts": {},
        "aliases": {},
    }


def finalize_spec(spec: dict) -> dict:
    spec["namespaces"] = sorted(spec["namespaces"])
    for mod in spec["modules"].values():
        mod["headers"] = sorted(mod["headers"])
    for fn in spec["functions"].values():
        if "overloadMetadata" in fn and len(fn["overloadMetadata"]) == len(fn["overloads"]):
            del fn["overloadMetadata"]
            fn["deprecated"] = True
    return spec


def record_module_header(spec: dict, header: str) -> None:
    parts = header.split("/")
    if len(parts) >= 3 and parts[0] == "nuski":
        name = parts[1]
        entry = spec["modules"].setdefault(name, {"target": f"Nuski::{name}", "headers": []})
        entry["headers"].append(header)


def scan_text(text: str, header: str = "nuski/test/sample.h", include_detail: bool = False) -> dict:
    spec = new_spec()
    record_module_header(spec, header)
    scan_namespace_body(spec, "", tokenize(text), header, include_detail)
    return finalize_spec(spec)


def generate(include_dir: Path = INCLUDE, include_detail: bool = False) -> dict:
    spec = new_spec()
    nuski_dir = include_dir / "nuski"
    if nuski_dir.exists():
        for path in sorted(nuski_dir.rglob("*.h")):
            header = path.relative_to(include_dir).as_posix()
            record_module_header(spec, header)
            tokens = tokenize(path.read_text(encoding="utf-8"))
            scan_namespace_body(spec, "", tokens, header, include_detail)
    return finalize_spec(spec)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path, help="Output path (default stdout)")
    parser.add_argument("--include-detail", action="store_true", help="Include detail namespaces")
    parser.add_argument("--include-dir", type=Path, default=INCLUDE, help="Root include directory")
    args = parser.parse_args()
    spec = generate(include_dir=args.include_dir, include_detail=args.include_detail)
    payload = json.dumps(spec, separators=(",", ":"), sort_keys=True)
    if args.output:
        args.output.write_text(payload + "\n", encoding="utf-8")
    else:
        print(payload)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
