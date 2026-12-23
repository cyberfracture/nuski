// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/html/css_subset.h>
#include <nuski/richtext/document.h>
#include <map>

namespace nuski::html {

inline constexpr std::array<std::string_view, 53> htmlTags{
    "a",   "abbr",  "b",   "blockquote", "br",    "caption", "center", "cite",   "code", "col",   "colgroup",
    "dd",  "del",   "div", "dl",         "dt",    "em",      "font",   "footer", "h1",   "h2",    "h3",
    "h4",  "h5",    "h6",  "hr",         "i",     "img",     "ins",    "li",     "mark", "ol",    "p",
    "pre", "q",     "s",   "section",    "small", "span",    "strong", "sub",    "sup",  "table", "tbody",
    "td",  "tfoot", "th",  "thead",      "tr",    "tt",      "u",      "ul",     "wbr"};

// Empty tag denotes a text node. Only approved link and image keys survive.
struct HtmlNode {
    std::string tag, text, href, imageKey, alt;
    CssDeclarations style;
    std::size_t colSpan{1}, rowSpan{1};
    float cellPadding{};
    bool signature{};
    std::size_t signatureStart{std::string::npos};
    std::vector<HtmlNode> children;
};

struct HtmlAppearance {
    ThemeTokens theme{themeTokens()};
    bool darkMode{};
    Color guardContrast(Color foreground, Color background, bool inheritedReader) const;
    void markSignatures(HtmlNode& body) const;
};

struct HtmlDocument {
    HtmlNode body;
    bool truncated{};
    richtext::RichDocument toRichDocument(const HtmlAppearance& appearance = {},
                                          float viewportWidth = 0) const;
};

HtmlDocument parseHtmlFragment(std::string_view html);
richtext::RichDocument parseHtml(std::string_view html, const HtmlAppearance& appearance = {});
bool allowedImageSource(std::string_view source);
// Zero-based image ordinals, including images with no src.
using RemoteImageSources = std::map<std::size_t, std::string>;
std::string injectRemoteImageSources(std::string_view html, const RemoteImageSources& sources);

} // namespace nuski::html
