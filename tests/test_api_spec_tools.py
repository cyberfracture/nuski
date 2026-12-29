#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Unit tests for API generation, compatibility checks and symbol queries."""

import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS_DIR = ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import check_api_compat as compat  # noqa: E402
import gen_api_spec  # noqa: E402
import nuski_api  # noqa: E402


TORTURE_CPP = r"""
#pragma once
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace demo {

using ByteVec = std::vector<unsigned char>;

class NUSKI_DEPRECATED("use b") OldBox {};
struct alignas(16) [[deprecated("old")]] OldRect {};
enum class [[deprecated("old")]] OldMode { A, B };
using OldBytes NUSKI_DEPRECATED("use b") = ByteVec;

struct Actions {
    NUSKI_DEPRECATED("use b") void a();
    void a(int n);
    [[nodiscard, deprecated("old")]] int value() const { return 1; }
    using Mode [[deprecated("old")]] = OldMode;
};

NUSKI_DEPRECATED("use b") void a();
[[deprecated("old")]] inline int oldValue() { return 1; }
template <class T> [[nodiscard]] NUSKI_DEPRECATED("use b") T read(T v);
void read();

template <class T>
using PairMap = std::vector<std::pair<std::string, std::vector<T>>>;

template <class T>
concept Printable = requires(T a) {
    { a.print() } -> std::same_as<void>;
};

struct alignas(16) PackedRect {
    float x{}, y{}, width{}, height{};
    std::uint32_t parent, padding[3];
    static constexpr int kStride = 16;
    constexpr bool empty() const noexcept { return width <= 0.0f; }
};

class BaseItem {
public:
    std::string label;
    Signal<> clicked;
};

class [[nodiscard]] WidgetBox final : public BaseItem, private PackedRect {
public:
    WidgetBox() : label{"ok"}, count_(0) {}
    explicit WidgetBox(int n) : count_{n} {}

    bool visible{true}, hovered{}, allowElide{}, textTruncated{};
    std::function<void(float availW, float availH)> onBreakpoint{};
    std::function<std::size_t(std::pair<int, int>)> selector;
    PackedRect maxSize{std::numeric_limits<float>::infinity(), 0.f, 0.f, 0.f};
    Signal<bool> toggled;
    Signal<> enterPressed, escapePressed;
    Signal<std::size_t, int> changed;

    template <class Fn>
        requires (!std::same_as<Fn, int>) && std::invocable<Fn&>
    [[nodiscard]] int apply(Fn&& fn) const { return fn(); }

    WidgetBox&& gap(float px)
        requires Printable<int> || std::same_as<int, int>
    {
        (void)px;
        return std::move(*this);
    }

private:
    int count_{0};
};

[[nodiscard]] class Builder {
public:
    template <class T>
    template <class U>
    void combine(T a, U b);
};

template <class T>
    requires Printable<T>
[[nodiscard]] T echoValue(T value) {
    return value;
}

template <class T>
WidgetBox(T) -> WidgetBox;

constexpr bool PackedRect::empty() const noexcept { return false; }

namespace detail {
struct HiddenHelper {
    int secret{};
    void touch();
};
inline int internalFn() { return 42; }
} // namespace detail

namespace font_detail {
struct HiddenFont {
    int id{};
};
} // namespace font_detail

} // namespace demo
"""


def run_cli(argv: list[str]) -> tuple[int, str, str]:
    out = io.StringIO()
    err = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = nuski_api.main(argv)
    return code, out.getvalue(), err.getvalue()


class TestScannerSyntax(unittest.TestCase):
    def setUp(self) -> None:
        self.spec = gen_api_spec.scan_text(TORTURE_CPP, header="nuski/demo/torture.h")

    def test_deprecated_types_and_aliases(self) -> None:
        for group, name in (("classes", "OldBox"), ("structs", "OldRect"), ("enums", "OldMode"),
                            ("aliases", "OldBytes"), ("aliases", "Actions::Mode")):
            self.assertIs(self.spec[group]["demo::" + name]["deprecated"], True)
        self.assertEqual(self.spec["aliases"]["demo::OldBytes"]["target"], "ByteVec")
        self.assertNotIn("deprecated", self.spec["classes"]["demo::WidgetBox"])
        tokens = gen_api_spec.tokenize('[[nodiscard]] NUSKI_DEPRECATED("use b") alignas(16) Box')
        self.assertEqual(tokens[gen_api_spec.skip_attrs(tokens, 0):], ["Box"])

    def test_deprecated_signatures(self) -> None:
        actions = self.spec["structs"]["demo::Actions"]
        self.assertNotIn("deprecated", actions)
        value = "[[nodiscard]] int value() const"
        self.assertEqual(actions["methods"], ["void a()", "void a(int n)", value])
        self.assertEqual(actions["methodMetadata"], {
            "void a()": {"deprecated": True}, value: {"deprecated": True},
        })
        funcs = self.spec["functions"]
        for name, sig in (("a", "void a()"), ("oldValue", "inline int oldValue()")):
            self.assertIs(funcs["demo::" + name]["deprecated"], True)
            self.assertEqual(funcs["demo::" + name]["overloads"], [sig])
        read = funcs["demo::read"]
        sig = "template<class T> [[nodiscard]] T read(T v)"
        self.assertEqual(read["overloads"], [sig, "void read()"])
        self.assertEqual(read["overloadMetadata"], {sig: {"deprecated": True}})
        self.assertNotIn("deprecated", read)

    def test_deprecation_does_not_leak_from_parameters_or_messages(self) -> None:
        spec = gen_api_spec.scan_text('[[nodiscard("deprecated")]] int f(int x [[deprecated]]);')
        self.assertNotIn("deprecated", spec["functions"]["f"])
        self.assertEqual(spec["functions"]["f"]["overloads"],
                         ['[[nodiscard("deprecated")]] int f(int x [[deprecated]])'])

    def test_brace_init_multi_fields_and_arrays(self) -> None:
        box = self.spec["classes"]["demo::WidgetBox"]
        field_map = {f["name"]: f["type"] for f in box["fields"]}
        for name in ("visible", "hovered", "allowElide", "textTruncated"):
            self.assertEqual(field_map.get(name), "bool")
        self.assertEqual(field_map.get("maxSize"), "PackedRect")
        rect = self.spec["structs"]["demo::PackedRect"]
        rect_fields = {f["name"]: f["type"] for f in rect["fields"]}
        self.assertEqual(rect_fields.get("parent"), "std::uint32_t")
        self.assertEqual(rect_fields.get("padding"), "std::uint32_t[3]")
        self.assertNotIn("kStride", rect_fields)

    def test_std_function_fields_not_methods(self) -> None:
        box = self.spec["classes"]["demo::WidgetBox"]
        field_names = {f["name"] for f in box["fields"]}
        self.assertIn("onBreakpoint", field_names)
        self.assertIn("selector", field_names)
        joined_methods = "\n".join(box["methods"])
        self.assertNotIn("onBreakpoint", joined_methods)
        self.assertNotIn("selector", joined_methods)

    def test_attributes_alignas_bases_and_nested_templates(self) -> None:
        self.assertIn("demo::Builder", self.spec["classes"])
        self.assertIn("demo::PackedRect", self.spec["structs"])
        box = self.spec["classes"]["demo::WidgetBox"]
        self.assertEqual(box["bases"], ["BaseItem"])
        builder = self.spec["classes"]["demo::Builder"]
        self.assertTrue(any("combine" in m for m in builder["methods"]))

    def test_signals_concepts_aliases_and_requires(self) -> None:
        box = self.spec["classes"]["demo::WidgetBox"]
        sigs = {s["name"]: s["payload"] for s in box["signals"]}
        self.assertEqual(sigs["toggled"], "bool")
        self.assertEqual(sigs["enterPressed"], "")
        self.assertEqual(sigs["escapePressed"], "")
        self.assertEqual(sigs["changed"], "std::size_t, int")
        self.assertIn("demo::Printable", self.spec["concepts"])
        self.assertIn("demo::ByteVec", self.spec["aliases"])
        self.assertIn("demo::PairMap", self.spec["aliases"])
        self.assertEqual(self.spec["aliases"]["demo::PairMap"]["template"], "template<class T>")
        self.assertEqual(
            self.spec["aliases"]["demo::PairMap"]["target"],
            "std::vector<std::pair<std::string, std::vector<T>>>",
        )
        self.assertTrue(any("requires" in m and "apply" in m for m in box["methods"]))
        self.assertTrue(any("requires" in m and "gap" in m for m in box["methods"]))

    def test_free_functions_skip_deduction_guides_and_out_of_line(self) -> None:
        funcs = self.spec["functions"]
        self.assertIn("demo::echoValue", funcs)
        self.assertNotIn("demo::WidgetBox", funcs)
        self.assertNotIn("demo::empty", funcs)

    def test_detail_namespace_exclusion_and_opt_in(self) -> None:
        self.assertNotIn("demo::detail", self.spec["namespaces"])
        self.assertNotIn("demo::font_detail", self.spec["namespaces"])
        self.assertNotIn("demo::detail::HiddenHelper", self.spec["structs"])
        self.assertNotIn("demo::detail::internalFn", self.spec["functions"])
        with_detail = gen_api_spec.scan_text(
            TORTURE_CPP, header="nuski/demo/torture.h", include_detail=True
        )
        self.assertIn("demo::detail", with_detail["namespaces"])
        self.assertIn("demo::font_detail", with_detail["namespaces"])
        self.assertIn("demo::detail::HiddenHelper", with_detail["structs"])
        self.assertIn("demo::detail::internalFn", with_detail["functions"])

    def test_shift_operators_in_enums_and_field_initializers(self) -> None:
        source = r"""
        namespace demo {
        enum class Flags { A = 1 << 0, B = 1 << 1, C = 1 << 2 };
        struct ShiftFields { int a = 1 << 1, b = 2; };
        }
        """
        spec = gen_api_spec.scan_text(source, header="nuski/demo/shifts.h")
        self.assertEqual(spec["enums"]["demo::Flags"]["values"], ["A", "B", "C"])
        fields = {f["name"]: f["type"] for f in spec["structs"]["demo::ShiftFields"]["fields"]}
        self.assertEqual(fields, {"a": "int", "b": "int"})
        self.assertEqual(
            gen_api_spec.tokenize("a << b >> c <= d >= e <=> f"),
            ["a", "<<", "b", ">>", "c", "<=", "d", ">=", "e", "<=>", "f"],
        )


class TestApiCompatibility(unittest.TestCase):
    def test_pure_virtual_requires_live_reviewed_replacement(self) -> None:
        existing = "virtual void close() = 0"
        method = "virtual int read() const =0 "
        old = {"classes": {"Stream": {"methods": [existing]}}}
        new = {"classes": {"Stream": {"methods": [existing, method, "virtual void reset(int n = 0)"]},
                           "NewStream": {"methods": [method]}}}
        issue = ("classes", "Stream", "added_pure_virtual", method)
        self.assertEqual(compat.compare(old, new), [issue])
        review = {"published": issue, "replacement": ("classes", "Stream", "methods", method)}
        self.assertEqual(compat.compare(old, new, [review]), [])
        review["replacement"] = ("classes", "Stream", "methods", "void missing()")
        self.assertEqual(compat.compare(old, new, [review]), [issue])

    def test_module_removal(self) -> None:
        old = {"modules": {"core": {}, "ui": {}}}
        new = {"modules": ["core", "app"]}
        issue = ("modules", "ui", "module", "ui")
        self.assertEqual(compat.compare(old, new), [issue])
        review = {"published": issue, "replacement": ("modules", "app", "module", "app")}
        self.assertEqual(compat.compare(old, new, [review]), [])

    def test_deprecation_preserves_declarations_and_removal_still_fails(self) -> None:
        api = 'class MARK Box { public: MARK void a(); }; MARK void f(); MARK void g(int); void g();'
        old = gen_api_spec.scan_text(api.replace("MARK", ""))
        new = gen_api_spec.scan_text(api.replace("MARK", 'NUSKI_DEPRECATED("use b")'))
        self.assertEqual(compat.compare(old, new), [])
        self.assertEqual(compat.declarations(old), compat.declarations(new))
        del new["functions"]["f"]
        self.assertIn(("functions", "f", "symbol", "f"), compat.compare(old, new))

    def test_reviewed_exception_schema(self) -> None:
        entry = {"published": ["modules", "ui", "module", "ui"],
                 "replacement": ["modules", "app", "module", "app"],
                 "category": "platform", "governanceRef": "decision-1", "migrationDoc": "migration.md"}
        for category in ("security", "platform", "correctness"):
            compat.validate_reviewed_exceptions("v1.0.0", [dict(entry, category=category)])
        compat.validate_reviewed_exceptions("v0.7.0", [{}])
        for key in entry:
            incomplete = entry.copy()
            del incomplete[key]
            with self.subTest(missing=key), self.assertRaisesRegex(ValueError, key):
                compat.validate_reviewed_exceptions("v1.2.0", [entry, incomplete])
        for key, value in (("category", "other"), ("published", []), ("replacement", []),
                           ("governanceRef", " "), ("migrationDoc", ""), ("governanceRef", 1),
                           ("migrationDoc", ["guide"])):
            with self.subTest(key=key, value=value), self.assertRaisesRegex(ValueError, key):
                compat.validate_reviewed_exceptions("v1.0.0", [dict(entry, **{key: value})])


class TestRealHeadersAndCli(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.spec = gen_api_spec.generate()
        cls.tmp = tempfile.TemporaryDirectory()
        cls.spec_path = Path(cls.tmp.name) / "nuski_api_spec.json"
        payload = json.dumps(cls.spec, separators=(",", ":"), sort_keys=True) + "\n"
        cls.spec_path.write_text(payload, encoding="utf-8")

    @classmethod
    def tearDownClass(cls) -> None:
        cls.tmp.cleanup()

    def test_top_level_keys_and_modules(self) -> None:
        expected_keys = {
            "namespaces", "modules", "classes", "structs", "enums",
            "functions", "concepts", "aliases",
        }
        self.assertTrue(expected_keys.issubset(self.spec.keys()))
        self.assertEqual(self.spec["modules"]["ui"]["target"], "Nuski::ui")
        self.assertEqual(self.spec["modules"]["core"]["target"], "Nuski::core")
        self.assertEqual(self.spec["modules"]["canvas"]["target"], "Nuski::canvas")
        for ns in self.spec["namespaces"]:
            self.assertFalse(gen_api_spec.is_detail_scope(ns), f"detail ns leaked: {ns}")

    def test_real_free_functions(self) -> None:
        required = (
            "nuski::ui::dsl::col",
            "nuski::ui::dsl::row",
            "nuski::ui::dsl::grid",
            "nuski::ui::dsl::button",
            "nuski::ui::dsl::checkbox",
            "nuski::ui::dsl::toggle",
            "nuski::ui::dsl::input",
            "nuski::ui::dsl::slider",
            "nuski::ui::dsl::spacer",
            "nuski::ui::dsl::when",
            "nuski::ui::dsl::forEach",
            "nuski::themeTokens",
            "nuski::makeComputed",
            "nuski::bindObservable",
            "nuski::agent::runAudits",
            "nuski::agent::auditPassive",
            "nuski::gpu::createPresenter",
            "nuski::canvas::decodeJpeg",
            "nuski::canvas::encodeQoi",
            "nuski::i18n::pluralCardinal",
        )
        funcs = self.spec["functions"]
        for name in required:
            self.assertIn(name, funcs, f"Missing free function {name}")
            self.assertTrue(funcs[name]["overloads"])

    def test_real_shifted_enums_are_complete(self) -> None:
        expected = {
            "nuski::ReadinessMask": ["None", "Readable", "Writable", "Error", "Hangup", "Invalid"],
            "nuski::window::Modifier": ["ModNone", "ModShift", "ModCtrl", "ModAlt", "ModSuper"],
            "nuski::ui::SemanticAction": [
                "None", "Click", "Focus", "Toggle", "Select", "Expand", "Collapse",
                "Increment", "Decrement", "SetValue", "SetTextSelection", "ScrollIntoView",
            ],
            "nuski::gfx::PrimFlag": [
                "VerticalGradient", "Bilinear", "StemDarkening", "PixelSnap", "PathMask",
                "Rotated", "TileRepeat", "RoundedSprite",
            ],
        }
        for name, values in expected.items():
            self.assertEqual(self.spec["enums"][name]["values"], values)

    def test_real_widget_fields_signals_and_container_query_box(self) -> None:
        btn = self.spec["classes"]["nuski::ui::Button"]
        self.assertIn({"name": "clicked", "payload": ""}, btn["signals"])
        widget = self.spec["classes"]["nuski::ui::Widget"]
        w_fields = {f["name"]: f["type"] for f in widget["fields"]}
        self.assertEqual(w_fields["semanticId"], "SemanticId")
        self.assertEqual(w_fields["visible"], "bool")
        self.assertEqual(w_fields["accessibleName"], "std::string")
        label = self.spec["classes"]["nuski::ui::Label"]
        self.assertIn("Widget", label["bases"])
        cqb = self.spec["classes"]["nuski::ui::ContainerQueryBox"]
        cqb_fields = {f["name"] for f in cqb["fields"]}
        self.assertIn("onBreakpoint", cqb_fields)
        self.assertIn("selector", cqb_fields)
        self.assertFalse(any("onBreakpoint" in m for m in cqb["methods"]))
        self.assertFalse(any("selector" in m for m in cqb["methods"]))

    def test_cli_symbol_queries(self) -> None:
        sp = str(self.spec_path)
        code, out, _ = run_cli(["--spec", sp, "--symbol", "dsl::col"])
        self.assertEqual(code, 0)
        self.assertIn("nuski/ui/dsl.h", out)
        self.assertIn("Nuski::ui", out)

        code, out, _ = run_cli(["--spec", sp, "--symbol", "Button::clicked"])
        self.assertEqual(code, 0)
        self.assertIn("signal", out)
        self.assertIn("Signal<>", out)

        code, out, _ = run_cli(["--spec", sp, "--symbol", "Label::accessibleName"])
        self.assertEqual(code, 0)
        self.assertIn("inherited from nuski::ui::Widget", out)
        self.assertIn("std::string", out)

        code, out, _ = run_cli(["--spec", sp, "--symbol", "Button::activate"])
        self.assertEqual(code, 0)
        self.assertIn("method nuski::ui::Button::activate", out)

    def test_cli_module_search_signals_and_caps(self) -> None:
        sp = str(self.spec_path)
        code, out, _ = run_cli(["--spec", sp, "--module", "Nuski::canvas", "--compact"])
        self.assertEqual(code, 0)
        self.assertIn("Nuski::canvas", out)

        code, out, _ = run_cli(["--spec", sp, "--search", "decodeJpeg"])
        self.assertEqual(code, 0)
        self.assertIn("nuski::canvas::decodeJpeg", out)

        code, out, _ = run_cli(["--spec", sp, "--signals", "ToggleSwitch", "--json"])
        self.assertEqual(code, 0)
        data = json.loads(out)
        sig_names = {s["name"] for s in data[0]["signals"]}
        self.assertIn("toggled", sig_names)
        self.assertIn("clicked", sig_names)

        code, default_out, _ = run_cli(["--spec", sp, "--symbol", "UiContext"])
        self.assertEqual(code, 0)
        self.assertLessEqual(len(default_out.encode("utf-8")), 2048)

        code, full_out, _ = run_cli(["--spec", sp, "--symbol", "UiContext", "--full"])
        self.assertEqual(code, 0)
        self.assertGreater(len(full_out.encode("utf-8")), len(default_out.encode("utf-8")))

        code, _, err = run_cli(["--spec", sp, "--symbol", "NoSuchNuskiSymbol"])
        self.assertEqual(code, 1)
        self.assertIn("Symbol not found", err)


if __name__ == "__main__":
    unittest.main()
