// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/theme.h>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::html {

inline constexpr std::array<std::string_view, 89> cssProperties{"color",
                                                                "background",
                                                                "background-color",
                                                                "text-decoration-color",
                                                                "border-top-color",
                                                                "border-right-color",
                                                                "border-bottom-color",
                                                                "border-left-color",
                                                                "border-color",
                                                                "border",
                                                                "border-top",
                                                                "border-right",
                                                                "border-bottom",
                                                                "border-left",
                                                                "border-width",
                                                                "border-top-width",
                                                                "border-right-width",
                                                                "border-bottom-width",
                                                                "border-left-width",
                                                                "border-style",
                                                                "border-top-style",
                                                                "border-right-style",
                                                                "border-bottom-style",
                                                                "border-left-style",
                                                                "border-collapse",
                                                                "border-spacing",
                                                                "border-radius",
                                                                "border-top-left-radius",
                                                                "border-top-right-radius",
                                                                "border-bottom-left-radius",
                                                                "border-bottom-right-radius",
                                                                "padding",
                                                                "padding-top",
                                                                "padding-right",
                                                                "padding-bottom",
                                                                "padding-left",
                                                                "margin",
                                                                "margin-top",
                                                                "margin-right",
                                                                "margin-bottom",
                                                                "margin-left",
                                                                "width",
                                                                "height",
                                                                "min-width",
                                                                "min-height",
                                                                "max-width",
                                                                "max-height",
                                                                "box-sizing",
                                                                "font-family",
                                                                "font-size",
                                                                "font-weight",
                                                                "font-style",
                                                                "font-variant",
                                                                "line-height",
                                                                "letter-spacing",
                                                                "word-spacing",
                                                                "text-align",
                                                                "text-decoration",
                                                                "text-decoration-line",
                                                                "text-decoration-style",
                                                                "text-transform",
                                                                "text-indent",
                                                                "white-space",
                                                                "word-break",
                                                                "word-wrap",
                                                                "overflow-wrap",
                                                                "vertical-align",
                                                                "direction",
                                                                "unicode-bidi",
                                                                "display",
                                                                "table-layout",
                                                                "list-style",
                                                                "list-style-type",
                                                                "list-style-position",
                                                                "float",
                                                                "clear",
                                                                "overflow",
                                                                "overflow-x",
                                                                "overflow-y",
                                                                "opacity",
                                                                "justify-content",
                                                                "align-items",
                                                                "align-self",
                                                                "flex-direction",
                                                                "flex-wrap",
                                                                "gap",
                                                                "column-gap",
                                                                "row-gap",
                                                                "visibility"};

struct CssDeclaration {
    std::string property, value;
};
using CssDeclarations = std::vector<CssDeclaration>;

// Values remain in source order so shorthands participate in the cascade.
CssDeclarations parseInlineCss(std::string_view source);
std::optional<Color> parseCssColor(std::string_view value, Color current = {});
std::optional<float> parseCssLength(std::string_view value, float em = 14, float percentBase = 100);

namespace detail {
std::vector<std::string_view> cssWords(std::string_view value);
}

} // namespace nuski::html
