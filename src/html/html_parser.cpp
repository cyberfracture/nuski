// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/html/html_document.h>
#include <nuski/core/unicode_norm.h>
#include <algorithm>
#include <charconv>
#include <iterator>
#include <utility>

namespace nuski::html {
namespace {
using View = std::string_view;
constexpr View ws = " \t\r\n\f";
constexpr View hexDigits = "0123456789abcdef";

std::string lower(View s) {
    std::string result(s);
    for (auto& c : result)
        if (c >= 'A' && c <= 'Z') c += 32;
    return result;
}

bool oneOf(View s, std::initializer_list<View> choices) {
    return std::ranges::find(choices, s) != choices.end();
}

std::string utf8(unsigned n) {
    if (!n || n > 0x10ffff || (n >= 0xd800 && n <= 0xdfff)) return "\xef\xbf\xbd";
    if (n < 128) return std::string(1, char(n));
    std::string bytes;
    unsigned count = n < 2048 ? 1 : n < 65536 ? 2 : 3;
    for (unsigned i = 0; i < count; ++i) {
        bytes += char(128 | (n & 63));
        n >>= 6;
    }
    bytes += char((256 - (128 >> count)) | n);
    std::ranges::reverse(bytes);
    return bytes;
}

std::string entity(View name) {
    constexpr std::pair<View, View> names[] = {{"amp", "&"},  {"lt", "<"},    {"gt", ">"},
                                               {"apos", "'"}, {"quot", "\""}, {"nbsp", "\xc2\xa0"}};
    for (auto [k, v] : names)
        if (name == k) return std::string(v);
    if (!name.starts_with('#')) return {};
    name.remove_prefix(1);
    bool hex = name.starts_with('x') || name.starts_with('X');
    if (hex) name.remove_prefix(1);
    unsigned n{};
    auto [ptr, ec] = std::from_chars(name.data(), name.data() + name.size(), n, hex ? 16 : 10);
    if (ec != std::errc{} || ptr != name.data() + name.size()) return {};
    return utf8(n);
}

std::string decode(View input) {
    std::string out;
    for (std::size_t i = 0; i < input.size(); ++i) {
        char c = input[i];
        if (c == '&') {
            auto token = input.substr(i + 1, 16);
            auto end = token.find(';');
            auto replacement = end == View::npos ? std::string{} : entity(token.substr(0, end));
            if (!replacement.empty()) {
                out += replacement;
                i += end + 1;
                continue;
            }
        }
        if (c == '\r' && input.substr(i, 2) == "\r\n") ++i;
        out += c == '\r' ? '\n' : c;
    }
    return out;
}

bool remoteToken(View s) { return s.size() == 32 && s.find_first_not_of(hexDigits) == s.npos; }

bool cid(View s) {
    constexpr View chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~@+";
    if (s.empty() || s.size() > 2048 || oneOf(s, {".", ".."})) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (chars.find(s[i]) != chars.npos) continue;
        if (s[i] != '%' || i + 2 >= s.size()) return false;
        auto digits = lower(s.substr(i + 1, 2));
        if (digits.find_first_not_of(hexDigits) != View::npos || digits == "00") return false;
        i += 2;
    }
    return true;
}

bool safeLink(View s) {
    if (s.size() > 2048 || s.find_first_of(" \t\n\r\f\\") != s.npos) return false;
    auto prefix = lower(s.substr(0, s.find(':')));
    return s.starts_with('#') || (s.find(':') != s.npos && oneOf(prefix, {"https", "http", "mailto", "tel"}));
}

struct Token {
    View raw, attrs;
    std::string name;
    bool closing{}, single{};
};

std::size_t tagEnd(View s) {
    char quote = 0;
    for (std::size_t i = 1; i < s.size(); ++i) {
        if (quote) {
            if (s[i] == quote) quote = 0;
        } else if (s[i] == '\'' || s[i] == '"')
            quote = s[i];
        else if (s[i] == '>')
            return i;
    }
    return s.npos;
}

View take(View& s, std::size_t count) {
    auto result = s.substr(0, count);
    s.remove_prefix(result.size());
    return result;
}

bool markup(View s) {
    if (s.size() < 2) return false;
    char c = s[1];
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '!' || c == '/' || c == '?';
}

bool selfClosing(View attrs);

Token next(View& s) {
    Token t;
    if (!s.starts_with('<') || !markup(s)) {
        t.raw = take(s, s.find('<', 1));
        return t;
    }
    if (s.starts_with("<!--")) {
        auto end = s.find("-->", 4);
        t.raw = take(s, end == s.npos ? s.size() : end + 3);
        t.name = "!";
        return t;
    }
    auto end = tagEnd(s);
    if (end == s.npos) {
        t.name = "!";
        t.raw = take(s, s.size());
        return t;
    }
    t.raw = take(s, end + 1);
    auto body = t.raw.substr(1, end - 1);
    t.closing = body.starts_with('/');
    if (t.closing) body.remove_prefix(1);
    t.name = lower(take(body, body.find_first_of(" \t\n\r\f/")));
    if (t.name.empty()) t.name = "!";
    t.single = selfClosing(body);
    if (t.single) body.remove_suffix(1);
    t.attrs = body;
    return t;
}

void skip(View& s, View chars = ws) { take(s, s.find_first_not_of(chars)); }

// Raw text can contain arbitrary '<', quotes, comments and apparent start tags.
void skipRawText(View& s, View name) {
    while (!s.empty()) {
        auto end = s.find("</");
        if (end == s.npos) {
            s = {};
            return;
        }
        s.remove_prefix(end + 2);
        if (lower(s.substr(0, name.size())) != name) continue;
        s.remove_prefix(name.size());
        skip(s);
        if (s.starts_with('>')) {
            s.remove_prefix(1);
            return;
        }
    }
}

template <class Fn> void scan(View s, Fn emit) {
    std::size_t templates = 0;
    while (!s.empty()) {
        auto t = next(s);
        if (oneOf(t.name, {"script", "style", "title", "noscript"})) {
            if (!t.closing && !t.single) skipRawText(s, t.name);
        } else if (t.name == "template") {
            if (t.closing) templates -= (templates != 0);
            else if (!t.single) ++templates;
        } else if (!templates && !emit(t))
            break;
    }
}

View attrValue(View& s) {
    skip(s);
    if (!s.starts_with('=')) return {};
    s.remove_prefix(1);
    skip(s);
    if (!s.starts_with('"') && !s.starts_with('\'')) return take(s, s.find_first_of(ws));
    char quote = s.front();
    s.remove_prefix(1);
    auto result = take(s, s.find(quote));
    if (!s.empty()) s.remove_prefix(1);
    return result;
}

std::pair<View, View> attribute(View& s) {
    skip(s, " \t\r\n\f/");
    auto key = take(s, s.find_first_of(" \t\n\r\f=/"));
    return {key, attrValue(s)};
}

bool selfClosing(View attrs) {
    if (!attrs.ends_with('/')) return false;
    if (attrs == "/") return true;
    if (View(" \t\r\n\f'\"").find(attrs[attrs.size() - 2]) == View::npos) return false;
    // An unquoted value consumes its slash, even when it starts after "= ".
    while (!attrs.empty()) {
        skip(attrs);
        if (attrs == "/") return true;
        attribute(attrs);
    }
    return false;
}

using Attributes = std::map<std::string, std::string, std::less<>>;
Attributes attributes(View s) {
    Attributes attrs;
    while (!s.empty() && attrs.size() < 64) {
        auto [key, value] = attribute(s);
        if (!key.empty() && key.size() < 64 && value.size() <= 16384)
            attrs.try_emplace(lower(key), decode(value));
    }
    return attrs;
}

int integer(View s, int fallback = 0) {
    if (s.empty()) return fallback;
    if (s.starts_with('+')) s.remove_prefix(1);
    int n{};
    auto [p, e] = std::from_chars(s.data(), s.data() + s.size(), n);
    return e == std::errc{} && p == s.data() + s.size() ? std::clamp(n, -10000, 10000) : fallback;
}

std::string dimension(View v) {
    if (integer(v, -1) >= 0) return std::string(v) + "px";
    return std::string(v);
}

std::string fontSize(View v) {
    int index = integer(v);
    if (v.starts_with('+') || v.starts_with('-')) index += 3;
    constexpr int sizes[] = {10, 13, 16, 18, 24, 32, 48};
    return std::to_string(sizes[std::clamp(index, 1, 7) - 1]) + "px";
}

void appendStyle(HtmlNode& n, View style) {
    auto css = parseInlineCss(style);
    n.style.insert(n.style.end(), std::make_move_iterator(css.begin()), std::make_move_iterator(css.end()));
}

void defaults(HtmlNode& n) {
    constexpr std::pair<View, View> styles[]{
        {"body", "font-size:14px;line-height:1.5;margin:12px"},
        {"img", "max-width:100%"},
        {"pre", "white-space:pre-wrap;font-family:monospace"},
        {"table", "border-collapse:collapse;max-width:100%"},
        {"blockquote", "margin:0 1em;padding-left:1em;border-left:2px solid #888"},
        {"center", "text-align:center"},
        {"mark", "background-color:yellow"},
        {"small", "font-size:0.83em"},
        {"sub", "vertical-align:sub"},
        {"sup", "vertical-align:super"},
        {"ol", "list-style-type:decimal"},
        {"ul", "list-style-type:disc"}};
    for (auto [tag, style] : styles)
        if (n.tag == tag) appendStyle(n, style);
}

void present(HtmlNode& n, View key, const std::string& value) {
    if (value.find(';') != value.npos) return;
    constexpr std::pair<View, View> aliases[] = {
        {"align", "text-align"}, {"valign", "vertical-align"}, {"bgcolor", "background-color"},
        {"color", "color"},      {"face", "font-family"},      {"dir", "direction"}};
    for (auto [attr, prop] : aliases)
        if (key == attr) appendStyle(n, std::string(prop) + ":" + value);
    if (key == "size" && n.tag == "font") appendStyle(n, "font-size:" + fontSize(value));
    if (key == "border") appendStyle(n, "border:" + dimension(value) + " solid");
    if (key == "cellspacing") appendStyle(n, "border-spacing:" + dimension(value));
    if (key == "width" || key == "height") appendStyle(n, std::string(key) + ":" + dimension(value));
}

void configure(HtmlNode& n, Attributes a) {
    defaults(n);
    for (auto& [k, v] : a) present(n, k, v);
    appendStyle(n, a["style"]);
    if (n.tag == "a" && safeLink(a["href"])) n.href = a["href"];
    if (n.tag == "img") {
        if (allowedImageSource(a["src"])) n.imageKey = a["src"];
        n.alt = a["alt"];
    }
    n.colSpan = std::max(1, integer(a["colspan"]));
    n.rowSpan = std::max(1, integer(a["rowspan"]));
    n.cellPadding = parseCssLength(dimension(a["cellpadding"])).value_or(0);
    n.signature = a["data-caduria-signature"] == "1";
    for (auto cls : detail::cssWords(a["class"]))
        if (oneOf(cls, {"moz-signature", "gmail_signature", "gmail_signature_prefix", "signature"}))
            n.signature = true;
}

struct Builder {
    HtmlDocument doc;
    std::vector<HtmlNode*> stack;
    std::size_t nodes{}, cells{};

    void close(std::initializer_list<View> tags, std::initializer_list<View> stops = {}) {
        for (auto i = stack.size(); i > 1; --i) {
            const auto& tag = stack[i - 1]->tag;
            if (oneOf(tag, stops)) return;
            if (!oneOf(tag, tags)) continue;
            stack.resize(i - 1);
            return;
        }
    }

    void closeImplicit(View tag) {
        if (oneOf(tag, {"p", "li", "div", "blockquote", "center", "dl", "dt", "dd", "ol", "ul", "table",
                        "section", "footer", "hr", "pre", "h1", "h2", "h3", "h4", "h5", "h6"}))
            close({"p"}, {"td", "th", "table"});
        if (tag == "li") close({"li"}, {"ol", "ul", "table", "td", "th"});
        bool section = oneOf(tag, {"thead", "tbody", "tfoot"});
        if (section || oneOf(tag, {"td", "th", "tr"})) close({"td", "th"}, {"tr", "table"});
        if (section || tag == "tr") close({"tr"}, {"thead", "tbody", "tfoot", "table"});
        if (section) close({"thead", "tbody", "tfoot"}, {"table"});
    }

    bool open(const Token& t) {
        closeImplicit(t.name);
        if (stack.size() >= richtext::RichDocument::maxDepth) return false;
        if (oneOf(t.name, {"td", "th"}) && ++cells > richtext::RichDocument::maxTableCells) return false;
        auto& n = stack.back()->children.emplace_back();
        n.tag = t.name;
        configure(n, attributes(t.attrs));
        if (!t.single && !oneOf(n.tag, {"img", "br", "hr", "col", "wbr"})) stack.push_back(&n);
        return true;
    }

    bool add(const Token& t) {
        if (++nodes > 65536) return false;
        if (t.name.empty()) {
            auto& parent = *stack.back();
            auto raw = t.raw;
            if (parent.tag == "pre" && parent.children.empty()) {
                if (raw.starts_with("\r\n"))
                    raw.remove_prefix(2);
                else if (raw.starts_with('\n'))
                    raw.remove_prefix(1);
            }
            parent.children.emplace_back().text = decode(raw);
        } else if (std::ranges::find(htmlTags, t.name) != htmlTags.end()) {
            if (t.closing)
                close({t.name});
            else
                return open(t);
        }
        return true;
    }
};
} // namespace

bool allowedImageSource(View s) {
    if (s.starts_with("cid:")) return cid(s.substr(4));
    if (s.starts_with("/cid/")) return cid(s.substr(5));
    return s.starts_with("/remote/") && remoteToken(s.substr(8));
}

HtmlDocument parseHtmlFragment(View html) {
    Builder b;
    b.doc.body.tag = "body";
    defaults(b.doc.body);
    b.stack.push_back(&b.doc.body);
    if (html.size() > 8 * 1024 * 1024 || html.find('\0') != html.npos || !core::isValidUtf8(html))
        b.doc.truncated = true;
    else
        scan(html, [&](const Token& t) {
            b.doc.truncated = !b.add(t);
            return !b.doc.truncated;
        });
    HtmlAppearance{}.markSignatures(b.doc.body);
    return std::move(b.doc);
}

std::string injectRemoteImageSources(View html, const RemoteImageSources& sources) {
    std::size_t ordinal = 0, offset = 0;
    std::string result;
    scan(html, [&](const Token& t) {
        if (t.name != "img" || t.closing) return true;
        auto i = sources.find(ordinal++);
        if (i == sources.end() || !remoteToken(i->second)) return true;
        auto begin = std::size_t(t.raw.data() - html.data());
        result += html.substr(offset, begin - offset);
        result += "<img src=\"/remote/" + i->second + "\"";
        auto attrs = attributes(t.attrs);
        for (auto key : {"width", "height", "alt", "style", "align"}) {
            if (!attrs.contains(key)) continue;
            result += " " + std::string(key) + "=\"";
            for (char c : attrs[key]) {
                if (c == '"')
                    result += "&quot;";
                else if (c == '&')
                    result += "&amp;";
                else
                    result += c;
            }
            result += '"';
        }
        result += '>';
        offset = begin + t.raw.size();
        return true;
    });
    result += html.substr(offset);
    return result;
}

namespace {
using namespace richtext;

struct Style {
    InlineStyle ink;
    BlockStyle box;
    Color backdrop, unguarded;
    bool reader{true}, muted{}, preserve{}, hidden{}, invisible{}, row{true};
    float viewport{}, height{}, spacing{2};
    bool collapse{}, fixed{};
    float size() const { return ink.fontSizePx > 0 ? ink.fontSizePx : 14; }
    float length(View v) const { return parseCssLength(v, size(), viewport).value_or(0); }
};

template <class T> T keyword(View value, std::initializer_list<std::pair<View, T>> values, T fallback) {
    for (auto [key, v] : values)
        if (value == key) return v;
    return fallback;
}

std::size_t sideIndex(std::size_t i, std::size_t count) {
    if (count == 3 && i == 3) return 1;
    return i % count;
}

constexpr View sides[] = {"top", "right", "bottom", "left"};

void insets(gfx::EdgeInsets& edges, View name, View value, const Style& s) {
    float* entries[] = {&edges.top, &edges.right, &edges.bottom, &edges.left};
    auto parts = detail::cssWords(value);
    if (parts.empty()) return;
    for (std::size_t i = 0; i < 4; ++i)
        if (name.find('-') == name.npos || name.ends_with(sides[i]))
            *entries[i] = s.length(parts[sideIndex(i, parts.size())]);
}

void borderValue(Border& b, View v, const Style& s) {
    if (auto c = parseCssColor(v, *s.ink.foreground))
        b.color = *c;
    else if (auto width = parseCssLength(v, s.size()))
        b.width = *width;
    else if (oneOf(v, {"thin", "medium", "thick"}))
        b.width = v == "thin" ? 1.f : v == "medium" ? 3.f : 5.f;
    else
        b.style = keyword(v,
                          {{"none", BorderStyle::None},
                           {"hidden", BorderStyle::None},
                           {"dotted", BorderStyle::Dotted},
                           {"dashed", BorderStyle::Dashed}},
                          BorderStyle::Solid);
}

void borders(Style& s, View k, View v) {
    auto& b = s.box.borders;
    Border* edges[] = {&b.top, &b.right, &b.bottom, &b.left};
    auto parts = detail::cssWords(v);
    if (parts.empty()) return;
    bool all = oneOf(k, {"border", "border-color", "border-style", "border-width"});
    bool shorthand = k == "border" || oneOf(k.substr(7), {"left", "right", "top", "bottom"});
    for (std::size_t i = 0; i < 4; ++i) {
        if (!all && k.find(sides[i]) == k.npos) continue;
        if (shorthand) {
            *edges[i] = {3, *s.ink.foreground, BorderStyle::None};
            for (auto part : parts) borderValue(*edges[i], part, s);
        } else
            borderValue(*edges[i], parts[sideIndex(i, parts.size())], s);
    }
}

void boxStyle(Style& s, View k, View v) {
    auto& box = s.box;
    if (k.starts_with("margin"))
        insets(box.margins, k, v, s);
    else if (k.starts_with("padding"))
        insets(box.padding, k, v, s);
    else if (k == "border-collapse")
        s.collapse = v == "collapse";
    else if (k == "border-spacing") {
        auto words = detail::cssWords(v);
        if (!words.empty()) s.spacing = s.length(words.front());
    } else if (k.ends_with("radius"))
        return;
    else if (k.starts_with("border"))
        borders(s, k, v);
    else if (k == "table-layout")
        s.fixed = v == "fixed";
}

void dimensions(Style& s, View k, View v) {
    auto& b = s.box;
    if (k == "width") {
        b.widthPercent = v.ends_with('%') ? parseCssLength(v).value_or(0) : 0;
        b.widthPx = b.widthPercent ? 0 : s.length(v);
    }
    if (k == "max-width") b.maxWidth = s.length(v);
    if (k == "min-width") b.minWidth = s.length(v);
    if (k == "height") s.height = s.length(v);
}

void layoutStyle(Style& s, View k, View v) {
    auto& b = s.box;
    if (k == "display") {
        s.hidden = v == "none";
        b.flexRow = oneOf(v, {"flex", "inline-flex"});
    }
    if (k == "visibility") s.invisible = v != "visible";
    if (k == "flex-direction") s.row = v.starts_with("row");
    if (k == "gap" || k == "column-gap") {
        auto words = detail::cssWords(v);
        if (!words.empty()) b.flexGap = s.length(words.back());
    }
    if (k == "float")
        b.floatMode = keyword(v, {{"left", FloatMode::Left}, {"right", FloatMode::Right}}, FloatMode::None);
    if (k == "clear")
        b.clear =
            keyword(v, {{"left", ClearMode::Left}, {"right", ClearMode::Right}, {"both", ClearMode::Both}},
                    ClearMode::None);
}

void alignment(Style& s, View k, View v) {
    auto& b = s.box;
    if (k == "text-align")
        b.align = keyword(v,
                          {{"center", TextAlign::Center},
                           {"right", TextAlign::Right},
                           {"end", TextAlign::Right},
                           {"justify", TextAlign::Justify}},
                          TextAlign::Left);
    if (k == "direction")
        b.direction = keyword(v, {{"rtl", gfx::BidiDirection::Rtl}, {"ltr", gfx::BidiDirection::Ltr}},
                              gfx::BidiDirection::Auto);
    if (k == "vertical-align")
        s.ink.verticalAlign =
            keyword(v, {{"sub", VerticalAlign::Sub}, {"super", VerticalAlign::Super}}, VerticalAlign::Normal);
    if (k == "list-style" || k == "list-style-type")
        for (auto part : detail::cssWords(v))
            b.listMarker = keyword(part,
                                   {{"none", ListMarker::None},
                                    {"circle", ListMarker::Circle},
                                    {"square", ListMarker::Square},
                                    {"disc", ListMarker::Disc},
                                    {"decimal", ListMarker::Decimal}},
                                   b.listMarker);
}

void setFamily(InlineStyle& ink, View v) {
    auto family = v.substr(0, v.find(','));
    if (family.size() >= 2 && (family.front() == '\'' || family.front() == '"') &&
        family.front() == family.back())
        family = family.substr(1, family.size() - 2);
    if (family.size() <= 256) ink.fontFamily = family;
}

void typography(Style& s, View k, View v) {
    auto& ink = s.ink;
    if (k == "font-size")
        ink.fontSizePx = std::clamp(parseCssLength(v, s.size(), s.size()).value_or(s.size()), 1.f, 256.f);
    if (k == "font-family") setFamily(ink, v);
    if (k == "font-weight") ink.bold = oneOf(v, {"bold", "bolder", "600", "700", "800", "900"});
    if (k == "font-style") ink.italic = v != "normal";
    if (k == "text-decoration" || k == "text-decoration-line") {
        ink.underline = v.find("underline") != v.npos;
        ink.strike = v.find("line-through") != v.npos;
    }
    if (k == "white-space") s.preserve = v.starts_with("pre") || v == "break-spaces";
}

void semantics(Style& s, const HtmlNode& n, const HtmlAppearance& a) {
    auto& ink = s.ink;
    if (oneOf(n.tag, {"strong", "b", "th"})) ink.bold = true;
    if (oneOf(n.tag, {"i", "em", "cite"})) ink.italic = true;
    if (oneOf(n.tag, {"tt", "code", "pre"})) ink.monospace = true;
    if (oneOf(n.tag, {"u", "ins"})) ink.underline = true;
    if (oneOf(n.tag, {"s", "del"})) ink.strike = true;
    if (!n.href.empty()) {
        ink.href = n.href;
        ink.foreground = a.theme.link;
        ink.underline = true;
        s.reader = false;
    }
    if (oneOf(n.tag, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
        s.box.headingLevel = n.tag.back() - '0';
        constexpr float scale[] = {2, 1.5f, 1.17f, 1, .83f, .67f};
        ink.fontSizePx = std::clamp(s.size() * scale[s.box.headingLevel - 1], 1.f, 256.f);
        ink.bold = true;
    }
}

bool structural(View tag) {
    return oneOf(tag, {"body",   "blockquote", "caption", "center", "dd",      "div",   "dl", "dt",
                       "footer", "h1",         "h2",      "h3",     "h4",      "h5",    "h6", "hr",
                       "li",     "ol",         "p",       "pre",    "section", "table", "td", "th",
                       "tr",     "thead",      "tbody",   "tfoot",  "ul"});
}

Style compute(const HtmlNode& n, const Style& parent, const HtmlAppearance& a) {
    Style s;
    s.viewport = parent.viewport;
    s.ink = parent.ink;
    s.ink.foreground = parent.unguarded;
    s.muted = parent.muted || n.signature;
    s.reader = parent.reader;
    s.preserve = parent.preserve;
    s.box.align = parent.box.align;
    s.box.direction = parent.box.direction;
    s.box.listMarker = parent.box.listMarker;
    semantics(s, n, a);
    for (auto& [k, v] : n.style) {
        if (k == "color") {
            s.ink.foreground = parseCssColor(v, *s.ink.foreground).value_or(*s.ink.foreground);
            s.reader = false;
        }
        typography(s, k, v);
    }
    for (auto& [k, v] : n.style) {
        if (k == "background-color") s.box.background = parseCssColor(v, *s.ink.foreground);
        boxStyle(s, k, v);
        dimensions(s, k, v);
        layoutStyle(s, k, v);
        alignment(s, k, v);
    }
    s.hidden |= s.invisible;
    s.box.flexRow &= s.row;
    s.backdrop = s.box.background ? blend(*s.box.background, parent.backdrop) : parent.backdrop;
    if (s.box.background) {
        if (structural(n.tag)) s.ink.background.reset();
        else s.ink.background = s.backdrop;
    }
    s.unguarded = *s.ink.foreground;
    s.ink.foreground = a.guardContrast(s.unguarded, s.backdrop, s.reader);
    return s;
}

BlockKind kind(View tag) {
    if (oneOf(tag, {"h1", "h2", "h3", "h4", "h5", "h6"})) return BlockKind::Heading;
    // Blockquote margins and padding already include the HTML indentation.
    // Use a container to avoid RichLayout's additional native quote indent.
    return keyword(tag,
                   {{"li", BlockKind::ListItem},
                    {"hr", BlockKind::Hr},
                    {"table", BlockKind::Table},
                    {"p", BlockKind::Paragraph}},
                   BlockKind::Container);
}

struct Flow {
    Block& block;
    bool pendingSpace{};

    Block& line() {
        if (block.children.empty()) return block;
        if (!pendingLine) {
            auto& p = block.children.emplace_back();
            p.style.align = block.style.align;
            p.style.direction = block.style.direction;
            pendingLine = true;
        }
        return block.children.back();
    }
    bool pendingLine{};

    void separate() { pendingSpace = pendingLine = false; }

    void append(View text, const InlineStyle& ink, bool preserve) {
        if (text.empty()) return;
        if (!preserve && text.find_first_not_of(ws) == text.npos) {
            pendingSpace = true;
            return;
        }
        auto& b = line();
        auto start = b.text.size();
        if (preserve)
            b.text += text;
        else
            for (char c : text) {
                if (ws.find(c) != ws.npos)
                    pendingSpace = true;
                else {
                    space(b);
                    b.text += c;
                }
            }
        if (b.text.size() == start) return;
        auto& span = b.spans.emplace_back();
        span.start = start;
        span.length = b.text.size() - start;
        span.style = ink;
    }

    void space(Block& b) {
        if (pendingSpace && !b.text.empty() && b.text.back() != '\n') b.text += ' ';
        pendingSpace = false;
    }
};

struct Renderer {
    const HtmlAppearance& appearance;

    void text(Flow& f, const HtmlNode& n, const Style& s) const {
        auto ink = s.ink;
        View v = n.text;
        if (ink.href.empty() && (s.muted || n.signatureStart < v.size())) {
            if (!s.muted) {
                f.append(v.substr(0, n.signatureStart), ink, s.preserve);
                v.remove_prefix(n.signatureStart);
            }
            ink.foreground = appearance.guardContrast(appearance.theme.textMuted, s.backdrop, true);
        }
        f.append(v, ink, s.preserve);
    }

    void image(Flow& f, const HtmlNode& n, const Style& s) const {
        auto& b = f.line();
        f.space(b);
        auto& span = b.spans.emplace_back();
        span.style = s.ink;
        span.start = b.text.size();
        span.length = 3;
        span.isImage = true;
        span.imageKey = n.imageKey;
        span.altText = n.alt;
        span.imgWidth = s.box.widthPx ? s.box.widthPx : s.viewport * s.box.widthPercent / 100;
        span.imgHeight = s.height;
        if (s.box.maxWidth > 0 && span.imgWidth > s.box.maxWidth) {
            span.imgHeight *= s.box.maxWidth / span.imgWidth;
            span.imgWidth = s.box.maxWidth;
        }
        b.text += "\xef\xbf\xbc";
    }

    // Rich text paints the table and its cells, with no separate section or row fills.
    static std::optional<Color> tableFill(std::optional<Color> own, std::optional<Color> inherited) {
        if (!inherited) return own;
        return own ? blend(*own, *inherited) : inherited;
    }

    void cell(TableData& data, const HtmlNode& n, const Style& parent, float pad,
              std::optional<Color> fill) {
        if (data.rows.empty()) data.rows.emplace_back();
        auto& c = data.rows.back().cells.emplace_back();
        c.colSpan = n.colSpan;
        c.rowSpan = n.rowSpan;
        auto s = compute(n, parent, appearance);
        c.style = s.box;
        c.style.background = tableFill(s.box.background, fill);
        if (pad && !std::ranges::any_of(n.style, [](auto& d) { return d.property.starts_with("padding"); }))
            c.style.padding = {pad, pad, pad, pad};
        auto& b = c.blocks.emplace_back();
        b.style.align = s.box.align;
        b.style.direction = s.box.direction;
        if (!s.hidden) children(b, n, s);
    }

    void rows(TableData& data, const HtmlNode& n, const Style& s, float pad, bool header,
              std::optional<Color> fill = {}) {
        for (auto& child : n.children) {
            if (oneOf(child.tag, {"td", "th"})) cell(data, child, s, pad, fill);
            if (!oneOf(child.tag, {"tr", "thead", "tbody", "tfoot"})) continue;
            auto next = compute(child, s, appearance);
            if (next.hidden) continue;
            if (child.tag == "tr") data.rows.emplace_back().isHeader = header;
            rows(data, child, next, pad, header || child.tag == "thead", tableFill(next.box.background, fill));
        }
    }

    void table(Block& b, const HtmlNode& n, const Style& s) {
        auto& data = b.table;
        data.borderCollapse = s.collapse;
        data.cellSpacing = s.spacing;
        data.fixedLayout = s.fixed;
        rows(data, n, s, n.cellPadding, false);
        std::size_t total = 0;
        for (auto& row : data.rows)
            for (auto& c : row.cells) total += c.colSpan;
        if (total > RichDocument::maxTableCells)
            for (auto& row : data.rows)
                for (auto& c : row.cells) c.colSpan = 1;
    }

    void element(Flow& f, const HtmlNode& n, const Style& s, int& index) {
        if (s.hidden) return;
        if (n.tag == "img") return image(f, n, s);
        if (n.tag == "br") {
            f.pendingSpace = false;
            return f.append("\n", s.ink, true);
        }
        if (!structural(n.tag)) {
            if (n.tag == "wbr") return f.append("\xe2\x80\x8b", s.ink, true);
            return inlineChildren(f, n, s, index);
        }
        block(f, n, s, index);
    }

    void block(Flow& f, const HtmlNode& n, const Style& s, int& index) {
        f.separate();
        if (n.tag == "table")
            for (auto& c : n.children)
                if (c.tag == "caption") element(f, c, compute(c, s, appearance), index);
        auto& b = f.block.children.emplace_back();
        b.style = s.box;
        b.kind = kind(n.tag);
        if (n.tag == "li")
            b.style.listIndex = ++index;
        else
            b.style.listMarker = ListMarker::None;
        if (n.tag == "table") return table(b, n, s);
        if (n.tag != "hr") children(b, n, s);
    }

    void inlineChildren(Flow& f, const HtmlNode& n, const Style& s, int& index) {
        for (auto& child : n.children) {
            if (child.tag.empty())
                text(f, child, s);
            else
                element(f, child, compute(child, s, appearance), index);
        }
    }
    void children(Block& b, const HtmlNode& n, const Style& s) {
        Flow f{b};
        int index = 0;
        inlineChildren(f, n, s, index);
    }
};
} // namespace

richtext::RichDocument HtmlDocument::toRichDocument(const HtmlAppearance& appearance, float width) const {
    Style initial;
    initial.viewport = std::max(0.f, width);
    initial.unguarded = appearance.theme.text;
    initial.backdrop = appearance.theme.surface;
    auto s = compute(body, initial, appearance);
    s.viewport = std::max(0.f, width - 24);
    RichDocument doc;
    auto& root = doc.blocks.emplace_back();
    root.kind = BlockKind::Container;
    root.style = s.box;
    Renderer{appearance}.children(root, body, s);
    return doc;
}

richtext::RichDocument parseHtml(View html, const HtmlAppearance& appearance) {
    return parseHtmlFragment(html).toRichDocument(appearance);
}
} // namespace nuski::html
