#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Generate the pure C++20 Unicode normalization tables used by Nuski::core."""

import argparse
from pathlib import Path
import unicodedata

ROOT = Path(__file__).resolve().parents[1]
MAX_CODEPOINT = 0x110000
HANGUL_S_BASE = 0xAC00
HANGUL_S_COUNT = 11172

# Word_Break values in the Case_Ignorable derivation that are not covered by
# the general-category portion of the property.
EXTRA_CASE_IGNORABLE = frozenset({
    0x0027, 0x002E, 0x003A, 0x00B7, 0x0387, 0x05F4, 0x2018, 0x2019, 0x2024,
    0x2027, 0xFE13, 0xFE52, 0xFE55, 0xFF07, 0xFF0E, 0xFF1A,
})


def decomposition(codepoint):
    raw = unicodedata.decomposition(chr(codepoint))
    if not raw:
        return None, False
    fields = raw.split()
    compatible = fields[0].startswith("<")
    first = 1 if compatible else 0
    return tuple(int(field, 16) for field in fields[first:]), compatible


def is_hangul_syllable(codepoint):
    return HANGUL_S_BASE <= codepoint < HANGUL_S_BASE + HANGUL_S_COUNT


def collect_decompositions():
    canonical = {}
    compatible = {}
    for cp in range(MAX_CODEPOINT):
        sequence, is_compatible = decomposition(cp)
        if sequence is None or is_hangul_syllable(cp):
            continue
        target = compatible if is_compatible else canonical
        target[cp] = sequence
    return canonical, compatible


def collect_case_mapping(method):
    result = {}
    for cp in range(MAX_CODEPOINT):
        source = chr(cp)
        mapped = getattr(source, method)()
        if mapped != source:
            result[cp] = tuple(ord(unit) for unit in mapped)
    return result


def collect_compositions(canonical):
    result = {}
    for composite, sequence in canonical.items():
        if len(sequence) != 2:
            continue
        source = "".join(chr(part) for part in sequence)
        if unicodedata.normalize("NFC", source) == chr(composite):
            result[sequence] = composite
    return result


def flush_range(ranges, start, last):
    if start is not None:
        ranges.append((start, last))
    return None, None


def collect_ranges(predicate):
    ranges = []
    start = None
    last = None
    for cp in range(MAX_CODEPOINT):
        if predicate(cp):
            if start is None:
                start = cp
            last = cp
        else:
            start, last = flush_range(ranges, start, last)
    flush_range(ranges, start, last)
    return ranges


def collect_value_ranges(value_for):
    ranges = []
    start = None
    last = None
    value = 0
    for cp in range(MAX_CODEPOINT):
        current = value_for(cp)
        if current != value or cp != (last + 1 if last is not None else cp):
            if start is not None and value:
                ranges.append((start, last, value))
            start = cp if current else None
            value = current
        last = cp
    if start is not None and value:
        ranges.append((start, last, value))
    return ranges


def pack_mapping(mapping):
    entries = []
    flat = []
    for cp in sorted(mapping):
        sequence = mapping[cp]
        packed = (len(sequence) << 24) | len(flat)
        entries.append((cp, packed))
        flat.extend(sequence)
    if len(flat) >= 1 << 24:
        raise ValueError("Mapping data overflow")
    return entries, flat


def format_rows(rows, per_line, indent="    "):
    lines = []
    for index in range(0, len(rows), per_line):
        lines.append(indent + " ".join(rows[index:index + per_line]))
    return "\n".join(lines)


def mapping_entry_rows(entries):
    return [f"{{{cp:#x}, {packed}u}}," for cp, packed in entries]


def scalar_rows(values):
    return [f"{cp:#x}," for cp in values]


def range_rows(ranges):
    return [f"{{{first:#x}, {last:#x}}}," for first, last in ranges]


def ccc_rows(ranges):
    return [f"{{{first:#x}, {last:#x}, {value}}}," for first, last, value in ranges]


def composition_rows(compositions):
    rows = []
    for sequence, composite in sorted(compositions.items()):
        first, second = sequence
        key = (first << 32) | second
        rows.append(f"{{{key:#x}ULL, {composite:#x}}},")
    return rows


def array_block(name, element_type, rows, per_line=1):
    count = len(rows)
    body = format_rows(rows, per_line)
    return f"constexpr std::array<{element_type}, {count}> {name}{{{{\n{body}\n}}}};\n"


def cased(codepoint):
    unit = chr(codepoint)
    return unit.islower() or unit.isupper() or unit.istitle()


def case_ignorable(codepoint):
    category = unicodedata.category(chr(codepoint))
    return category in {"Mn", "Me", "Cf", "Lm", "Sk"} or codepoint in EXTRA_CASE_IGNORABLE


def letter_or_number(codepoint):
    return unicodedata.category(chr(codepoint))[0] in {"L", "N"}


def build_tables():
    canonical, compatible = collect_decompositions()
    lower = collect_case_mapping("lower")
    fold = collect_case_mapping("casefold")
    return {
        "canonical": canonical,
        "compatible": compatible,
        "lower": lower,
        "fold": fold,
        "compositions": collect_compositions(canonical),
        "ccc": collect_value_ranges(lambda cp: unicodedata.combining(chr(cp))),
        "letters_numbers": collect_ranges(letter_or_number),
        "cased": collect_ranges(cased),
        "case_ignorable": collect_ranges(case_ignorable),
    }


def render_arrays(tables):
    chunks = []
    for key in ("canonical", "compatible", "lower", "fold"):
        entries, flat = pack_mapping(tables[key])
        chunks.append(array_block(f"{key}_entries", "MappingEntry", mapping_entry_rows(entries)))
        chunks.append(array_block(f"{key}_data", "char32_t", scalar_rows(flat), 12))
    chunks.append(array_block("composition_entries", "CompositionEntry",
                              composition_rows(tables["compositions"])))
    chunks.append(array_block("ccc_ranges", "ValueRange", ccc_rows(tables["ccc"])))
    chunks.append(array_block("letter_number_ranges", "CodeRange", range_rows(tables["letters_numbers"]), 2))
    chunks.append(array_block("cased_ranges", "CodeRange", range_rows(tables["cased"]), 2))
    chunks.append(array_block("case_ignorable_ranges", "CodeRange", range_rows(tables["case_ignorable"]), 2))
    return "\n".join(chunks)


def source_template():
    return r'''// SPDX-License-Identifier: (GPL-3.0-only OR LicenseRef-Nuski-Commercial) AND Unicode-3.0
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// SPDX-FileCopyrightText: 2024 Unicode, Inc.
// Generated by scripts/gen_unicode_norm.py from Python's Unicode @UNICODE_VERSION@ UCD.
#include <nuski/core/unicode_norm.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace nuski::core {
namespace {

struct MappingEntry {
    char32_t cp;
    std::uint32_t packed;
};

struct CompositionEntry {
    std::uint64_t key;
    char32_t composite;
};

struct ValueRange {
    char32_t first;
    char32_t last;
    std::uint8_t value;
};

struct CodeRange {
    char32_t first;
    char32_t last;
};

@TABLES@

constexpr char32_t hangulSBase = 0xAC00;
constexpr char32_t hangulLBase = 0x1100;
constexpr char32_t hangulVBase = 0x1161;
constexpr char32_t hangulTBase = 0x11A7;
constexpr char32_t hangulLCount = 19;
constexpr char32_t hangulVCount = 21;
constexpr char32_t hangulTCount = 28;
constexpr char32_t hangulNCount = hangulVCount * hangulTCount;
constexpr char32_t hangulSCount = hangulLCount * hangulNCount;
constexpr std::size_t noIndex = static_cast<std::size_t>(-1);

bool surrogate(char32_t cp) noexcept {
    return cp >= 0xD800 && cp <= 0xDFFF;
}

std::size_t utf8SequenceSize(unsigned char lead) noexcept {
    if (lead < 0x80) return 1;
    if (lead < 0xC2 || lead > 0xF4) return 0;
    if (lead < 0xE0) return 2;
    return lead < 0xF0 ? 3 : 4;
}

std::size_t utf8ScalarSize(std::string_view bytes) noexcept {
    const auto lead = static_cast<unsigned char>(bytes.front());
    const auto size = utf8SequenceSize(lead);
    if (size <= 1) return size;
    if (bytes.size() < size) return 0;
    char32_t cp = lead & (0x7Fu >> size);
    for (std::size_t i = 1; i < size; ++i) {
        const auto byte = static_cast<unsigned char>(bytes[i]);
        if ((byte & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (byte & 0x3F);
    }
    constexpr std::array minimum{0u, 0u, 0x80u, 0x800u, 0x10000u};
    return cp >= minimum[size] && cp <= 0x10FFFF && !surrogate(cp) ? size : 0;
}

std::vector<char32_t> decodeUtf8(std::string_view text) {
    std::vector<char32_t> result;
    result.reserve(text.size());
    while (!text.empty()) {
        const auto size = utf8ScalarSize(text);
        if (size == 0) throw std::invalid_argument("Invalid UTF-8 input");
        const auto lead = static_cast<unsigned char>(text.front());
        char32_t cp = lead;
        if (size > 1) {
            cp = lead & (0x7Fu >> size);
            for (std::size_t i = 1; i < size; ++i) {
                cp = (cp << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
            }
        }
        result.push_back(cp);
        text.remove_prefix(size);
    }
    return result;
}

void appendUtf8(std::string& output, char32_t cp) {
    if (cp < 0x80) {
        output += static_cast<char>(cp);
        return;
    }
    const unsigned extra = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
    constexpr std::array prefix{0u, 0xC0u, 0xE0u, 0xF0u};
    output += static_cast<char>(prefix[extra] | (cp >> (extra * 6)));
    for (unsigned i = extra; i > 0; --i) {
        output += static_cast<char>(0x80 | ((cp >> ((i - 1) * 6)) & 0x3F));
    }
}

std::string encodeUtf8(std::span<const char32_t> input) {
    std::string output;
    for (const auto cp : input) appendUtf8(output, cp);
    return output;
}

template<std::size_t N>
const MappingEntry* findMapping(const std::array<MappingEntry, N>& entries, char32_t cp) noexcept {
    const auto it = std::lower_bound(entries.begin(), entries.end(), cp,
                                     [](const MappingEntry& entry, char32_t key) {
                                         return entry.cp < key;
                                     });
    if (it == entries.end() || it->cp != cp) return nullptr;
    return &*it;
}

template<std::size_t N>
std::span<const char32_t> mappingSequence(const MappingEntry& entry,
                                          const std::array<char32_t, N>& data) noexcept {
    const auto offset = entry.packed & 0x00FFFFFFu;
    const auto length = entry.packed >> 24;
    return {data.data() + offset, length};
}

template<std::size_t E, std::size_t D>
std::span<const char32_t> lookupMapping(const std::array<MappingEntry, E>& entries,
                                        const std::array<char32_t, D>& data,
                                        char32_t cp) noexcept {
    const auto* entry = findMapping(entries, cp);
    return entry ? mappingSequence(*entry, data) : std::span<const char32_t>{};
}

std::uint8_t combiningClass(char32_t cp) noexcept {
    const auto it = std::upper_bound(ccc_ranges.begin(), ccc_ranges.end(), cp,
                                     [](char32_t key, const ValueRange& range) {
                                         return key < range.first;
                                     });
    if (it == ccc_ranges.begin()) return 0;
    const auto& range = *std::prev(it);
    return cp <= range.last ? range.value : 0;
}

template<std::size_t N>
bool inRanges(const std::array<CodeRange, N>& ranges, char32_t cp) noexcept {
    const auto it = std::upper_bound(ranges.begin(), ranges.end(), cp,
                                     [](char32_t key, const CodeRange& range) {
                                         return key < range.first;
                                     });
    if (it == ranges.begin()) return false;
    return cp <= std::prev(it)->last;
}

bool hangulSyllable(char32_t cp) noexcept {
    return cp >= hangulSBase && cp < hangulSBase + hangulSCount;
}

void appendOrdered(char32_t cp, std::vector<char32_t>& output) {
    output.push_back(cp);
    const auto cc = combiningClass(cp);
    if (cc == 0) return;
    auto index = output.size() - 1;
    while (index > 0 && combiningClass(output[index - 1]) > cc) {
        std::swap(output[index - 1], output[index]);
        --index;
    }
}

void appendHangulDecomposition(char32_t cp, std::vector<char32_t>& output) {
    const auto syllableIndex = cp - hangulSBase;
    const auto lead = hangulLBase + syllableIndex / hangulNCount;
    const auto vowel = hangulVBase + (syllableIndex % hangulNCount) / hangulTCount;
    const auto trailing = hangulTBase + syllableIndex % hangulTCount;
    appendOrdered(lead, output);
    appendOrdered(vowel, output);
    if (trailing != hangulTBase) appendOrdered(trailing, output);
}

std::span<const char32_t> decompositionFor(char32_t cp, bool compatible) {
    if (compatible) {
        const auto sequence = lookupMapping(compatible_entries, compatible_data, cp);
        if (!sequence.empty()) return sequence;
    }
    return lookupMapping(canonical_entries, canonical_data, cp);
}

void appendDecomposed(char32_t cp, bool compatible, std::vector<char32_t>& output) {
    if (hangulSyllable(cp)) {
        appendHangulDecomposition(cp, output);
        return;
    }
    const auto sequence = decompositionFor(cp, compatible);
    if (sequence.empty()) {
        appendOrdered(cp, output);
        return;
    }
    for (const auto part : sequence) appendDecomposed(part, compatible, output);
}

std::vector<char32_t> decomposeUtf8(std::string_view text, bool compatible) {
    std::vector<char32_t> output;
    for (const auto cp : decodeUtf8(text)) appendDecomposed(cp, compatible, output);
    return output;
}

char32_t composeHangul(char32_t first, char32_t second) noexcept {
    if (first >= hangulLBase && first < hangulLBase + hangulLCount &&
        second >= hangulVBase && second < hangulVBase + hangulVCount) {
        return hangulSBase + (first - hangulLBase) * hangulNCount +
               (second - hangulVBase) * hangulTCount;
    }
    const auto syllableIndex = first - hangulSBase;
    if (hangulSyllable(first) && syllableIndex % hangulTCount == 0 &&
        second > hangulTBase && second < hangulTBase + hangulTCount) {
        return first + second - hangulTBase;
    }
    return 0;
}

char32_t composePair(char32_t first, char32_t second) noexcept {
    if (const auto hangul = composeHangul(first, second)) return hangul;
    const std::uint64_t key = (static_cast<std::uint64_t>(first) << 32) | second;
    const auto it = std::lower_bound(composition_entries.begin(), composition_entries.end(), key,
                                     [](const CompositionEntry& entry, std::uint64_t wanted) {
                                         return entry.key < wanted;
                                     });
    return it != composition_entries.end() && it->key == key ? it->composite : 0;
}

std::vector<char32_t> composeScalars(std::span<const char32_t> input) {
    std::vector<char32_t> output;
    output.reserve(input.size());
    std::size_t starterIndex = noIndex;
    std::uint8_t lastClass = 0;
    for (const auto cp : input) {
        const auto cc = combiningClass(cp);
        bool composed = false;
        if (starterIndex != noIndex && (lastClass < cc || lastClass == 0)) {
            const auto composite = composePair(output[starterIndex], cp);
            if (composite != 0) {
                output[starterIndex] = composite;
                composed = true;
            }
        }
        if (composed) continue;
        if (cc == 0) {
            starterIndex = output.size();
            lastClass = 0;
        } else {
            lastClass = cc;
        }
        output.push_back(cp);
    }
    return output;
}

std::string normalize(std::string_view text, bool compatible) {
    const auto decomposed = decomposeUtf8(text, compatible);
    return encodeUtf8(composeScalars(decomposed));
}

template<std::size_t E, std::size_t D>
void appendMapped(char32_t cp, const std::array<MappingEntry, E>& entries,
                  const std::array<char32_t, D>& data, std::string& output) {
    const auto sequence = lookupMapping(entries, data, cp);
    if (sequence.empty()) {
        appendUtf8(output, cp);
        return;
    }
    for (const auto part : sequence) appendUtf8(output, part);
}

std::string mapString(std::string_view text, bool folding) {
    const auto input = decodeUtf8(text);
    std::string output;
    for (const auto cp : input) {
        if (folding) {
            appendMapped(cp, fold_entries, fold_data, output);
        } else {
            appendMapped(cp, lower_entries, lower_data, output);
        }
    }
    return output;
}

bool casedBefore(std::span<const char32_t> input, std::size_t index) noexcept {
    while (index > 0) {
        --index;
        if (inRanges(case_ignorable_ranges, input[index])) continue;
        return inRanges(cased_ranges, input[index]);
    }
    return false;
}

bool casedAfter(std::span<const char32_t> input, std::size_t index) noexcept {
    for (++index; index < input.size(); ++index) {
        if (inRanges(case_ignorable_ranges, input[index])) continue;
        return inRanges(cased_ranges, input[index]);
    }
    return false;
}

std::string lowercase(std::string_view text) {
    const auto input = decodeUtf8(text);
    std::string output;
    for (std::size_t i = 0; i < input.size(); ++i) {
        const auto cp = input[i];
        if (cp == 0x03A3 && casedBefore(input, i) && !casedAfter(input, i)) {
            appendUtf8(output, 0x03C2);
        } else {
            appendMapped(cp, lower_entries, lower_data, output);
        }
    }
    return output;
}

} // namespace

bool isValidUtf8(std::string_view text) noexcept {
    while (!text.empty()) {
        const auto size = utf8ScalarSize(text);
        if (size == 0) return false;
        text.remove_prefix(size);
    }
    return true;
}

std::string normalizeNfc(std::string_view text) {
    return normalize(text, false);
}

std::string normalizeNfkc(std::string_view text) {
    return normalize(text, true);
}

std::string caseFold(std::string_view text) {
    return mapString(text, true);
}

std::string toLower(std::string_view text) {
    return lowercase(text);
}

bool isLetterOrNumber(char32_t codepoint) noexcept {
    return inRanges(letter_number_ranges, codepoint);
}

std::string truncateUtf8Bytes(std::string_view text, std::size_t maxBytes) {
    auto end = std::min(maxBytes, text.size());
    while (end > 0 && end < text.size() &&
           (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
        --end;
    }
    const auto prefix = text.substr(0, end);
    if (!isValidUtf8(prefix)) throw std::invalid_argument("Invalid UTF-8 input");
    return std::string(prefix);
}

} // namespace nuski::core
'''


def render_source(tables):
    source = source_template()
    source = source.replace("@UNICODE_VERSION@", unicodedata.unidata_version)
    return source.replace("@TABLES@", render_arrays(tables).rstrip())


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path,
                        default=ROOT / "src/core/unicode_norm.cpp",
                        help="generated C++ source path")
    parser.add_argument("--check", action="store_true",
                        help="verify that the output is already up to date")
    return parser.parse_args()


def main():
    args = parse_args()
    rendered = render_source(build_tables())
    if args.check:
        return 0 if args.output.read_text(encoding="utf-8") == rendered else 1
    args.output.write_text(rendered, encoding="utf-8")
    print(f"Generated {args.output} using Unicode {unicodedata.unidata_version}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
