// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/html/css_subset.h>
#include "../core/float_chars.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace nuski::html {
namespace {
using View = std::string_view;
constexpr View spaces = " \t\r\n\f";

View trim(View s) {
    auto i = s.find_first_not_of(spaces);
    return i == s.npos ? View{} : s.substr(i, s.find_last_not_of(spaces) - i + 1);
}

std::string lower(View s) {
    std::string out(trim(s));
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c += 32;
    return out;
}

std::optional<float> number(View s) {
    if (s.starts_with('+')) {
        s.remove_prefix(1);
        if (s.starts_with('-')) return {};
    }
    if (s.empty()) return {};
    float n{};
    auto [end, error] = core::detail::fromCharsFloat(s.data(), s.data() + s.size(), n);
    if (error != std::errc{} || end != s.data() + s.size() || !std::isfinite(n)) return {};
    return n;
}

Color rgb(unsigned n) { return {std::uint8_t(n >> 16), std::uint8_t(n >> 8), std::uint8_t(n), 255}; }

std::optional<Color> hex(View s) {
    if (s.size() != 3 && s.size() != 4 && s.size() != 6 && s.size() != 8) return {};
    unsigned n{};
    if (std::from_chars(s.data(), s.data() + s.size(), n, 16).ptr != s.data() + s.size()) return {};
    if (s.size() == 3 || s.size() == 6) n = s.size() == 3 ? n * 16 + 15 : n * 256 + 255;
    if (s.size() <= 4) n = ((n & 0xf000) << 12 | (n & 0xf00) << 8 | (n & 0xf0) << 4 | (n & 15)) * 17;
    auto color = rgb(n >> 8);
    color.a = std::uint8_t(n);
    return color;
}

std::uint8_t channel(float x) { return static_cast<std::uint8_t>(std::round(std::clamp(x, 0.f, 1.f) * 255)); }

Color hsl(float h, float s, float l) {
    h = std::fmod(h, 360.f) / 30 + 12;
    float a = s * std::min(l, 1 - l);
    auto f = [=](float n) {
        float k = std::fmod(n + h, 12.f);
        return channel(l - a * std::clamp(std::min(k - 3, 9 - k), -1.f, 1.f));
    };
    return {f(0), f(8), f(4), 255};
}

std::optional<float> degrees(View s) {

    if (s.ends_with("deg")) s.remove_suffix(3);
    return number(s);
}
std::optional<float> component(View s, std::size_t i, bool hue) {
    if (hue && i == 0) return degrees(s);
    bool pct = s.ends_with('%');
    if (pct) s.remove_suffix(1);
    if (hue && i < 3 && !pct) return {};
    auto n = number(s);
    if (!n) return {};
    return std::clamp(*n / (pct ? 100.f : i == 3 ? 1.f : 255.f), 0.f, 1.f);
}

std::vector<View> arguments(View s) {
    std::vector<View> args;
    bool commas = s.find(',') != s.npos;
    while (!s.empty() && args.size() < 5) {
        auto end = s.find_first_of(commas ? View(",") : View("/ \t\n\r\f"));
        args.push_back(trim(s.substr(0, end)));
        if (end == s.npos) break;
        s = trim(s.substr(end + std::size_t(commas)));
        if (!commas && args.size() == 3) {
            if (!s.starts_with('/')) return {};
            s = trim(s.substr(1));
        }
        if (s.empty() || s.starts_with('/')) return {};
    }
    return args;
}

bool colorFunction(View name) { return name == "hsl" || name == "hsla" || name == "rgb" || name == "rgba"; }

std::optional<Color> functional(View s) {
    auto p = s.find('(');
    if (p == s.npos) return {};
    auto kind = s.substr(0, p);
    bool hue = kind.starts_with("hsl");
    if (!colorFunction(kind)) return {};
    auto args = arguments(trim(s.substr(p + 1, s.size() - p - 2)));
    if (args.size() != 3 && args.size() != 4) return {};
    float v[4]{0, 0, 0, 1};
    for (std::size_t i = 0; i < args.size(); ++i) {
        auto n = component(args[i], i, hue);
        if (!n) return {};
        v[i] = *n;
    }
    Color c = hue ? hsl(v[0], v[1], v[2]) : Color{channel(v[0]), channel(v[1]), channel(v[2]), 255};
    c.a = channel(v[3]);
    return c;
}

constexpr std::pair<View, unsigned> colors[]{{"aliceblue", 0xf0f8ff},
                                             {"antiquewhite", 0xfaebd7},
                                             {"aqua", 0x00ffff},
                                             {"aquamarine", 0x7fffd4},
                                             {"azure", 0xf0ffff},
                                             {"beige", 0xf5f5dc},
                                             {"bisque", 0xffe4c4},
                                             {"black", 0x000000},
                                             {"blanchedalmond", 0xffebcd},
                                             {"blue", 0x0000ff},
                                             {"blueviolet", 0x8a2be2},
                                             {"brown", 0xa52a2a},
                                             {"burlywood", 0xdeb887},
                                             {"cadetblue", 0x5f9ea0},
                                             {"chartreuse", 0x7fff00},
                                             {"chocolate", 0xd2691e},
                                             {"coral", 0xff7f50},
                                             {"cornflowerblue", 0x6495ed},
                                             {"cornsilk", 0xfff8dc},
                                             {"crimson", 0xdc143c},
                                             {"cyan", 0x00ffff},
                                             {"darkblue", 0x00008b},
                                             {"darkcyan", 0x008b8b},
                                             {"darkgoldenrod", 0xb8860b},
                                             {"darkgray", 0xa9a9a9},
                                             {"darkgreen", 0x006400},
                                             {"darkgrey", 0xa9a9a9},
                                             {"darkkhaki", 0xbdb76b},
                                             {"darkmagenta", 0x8b008b},
                                             {"darkolivegreen", 0x556b2f},
                                             {"darkorange", 0xff8c00},
                                             {"darkorchid", 0x9932cc},
                                             {"darkred", 0x8b0000},
                                             {"darksalmon", 0xe9967a},
                                             {"darkseagreen", 0x8fbc8f},
                                             {"darkslateblue", 0x483d8b},
                                             {"darkslategray", 0x2f4f4f},
                                             {"darkslategrey", 0x2f4f4f},
                                             {"darkturquoise", 0x00ced1},
                                             {"darkviolet", 0x9400d3},
                                             {"deeppink", 0xff1493},
                                             {"deepskyblue", 0x00bfff},
                                             {"dimgray", 0x696969},
                                             {"dimgrey", 0x696969},
                                             {"dodgerblue", 0x1e90ff},
                                             {"firebrick", 0xb22222},
                                             {"floralwhite", 0xfffaf0},
                                             {"forestgreen", 0x228b22},
                                             {"fuchsia", 0xff00ff},
                                             {"gainsboro", 0xdcdcdc},
                                             {"ghostwhite", 0xf8f8ff},
                                             {"gold", 0xffd700},
                                             {"goldenrod", 0xdaa520},
                                             {"gray", 0x808080},
                                             {"green", 0x008000},
                                             {"greenyellow", 0xadff2f},
                                             {"grey", 0x808080},
                                             {"honeydew", 0xf0fff0},
                                             {"hotpink", 0xff69b4},
                                             {"indianred", 0xcd5c5c},
                                             {"indigo", 0x4b0082},
                                             {"ivory", 0xfffff0},
                                             {"khaki", 0xf0e68c},
                                             {"lavender", 0xe6e6fa},
                                             {"lavenderblush", 0xfff0f5},
                                             {"lawngreen", 0x7cfc00},
                                             {"lemonchiffon", 0xfffacd},
                                             {"lightblue", 0xadd8e6},
                                             {"lightcoral", 0xf08080},
                                             {"lightcyan", 0xe0ffff},
                                             {"lightgoldenrodyellow", 0xfafad2},
                                             {"lightgray", 0xd3d3d3},
                                             {"lightgreen", 0x90ee90},
                                             {"lightgrey", 0xd3d3d3},
                                             {"lightpink", 0xffb6c1},
                                             {"lightsalmon", 0xffa07a},
                                             {"lightseagreen", 0x20b2aa},
                                             {"lightskyblue", 0x87cefa},
                                             {"lightslategray", 0x778899},
                                             {"lightslategrey", 0x778899},
                                             {"lightsteelblue", 0xb0c4de},
                                             {"lightyellow", 0xffffe0},
                                             {"lime", 0x00ff00},
                                             {"limegreen", 0x32cd32},
                                             {"linen", 0xfaf0e6},
                                             {"magenta", 0xff00ff},
                                             {"maroon", 0x800000},
                                             {"mediumaquamarine", 0x66cdaa},
                                             {"mediumblue", 0x0000cd},
                                             {"mediumorchid", 0xba55d3},
                                             {"mediumpurple", 0x9370db},
                                             {"mediumseagreen", 0x3cb371},
                                             {"mediumslateblue", 0x7b68ee},
                                             {"mediumspringgreen", 0x00fa9a},
                                             {"mediumturquoise", 0x48d1cc},
                                             {"mediumvioletred", 0xc71585},
                                             {"midnightblue", 0x191970},
                                             {"mintcream", 0xf5fffa},
                                             {"mistyrose", 0xffe4e1},
                                             {"moccasin", 0xffe4b5},
                                             {"navajowhite", 0xffdead},
                                             {"navy", 0x000080},
                                             {"oldlace", 0xfdf5e6},
                                             {"olive", 0x808000},
                                             {"olivedrab", 0x6b8e23},
                                             {"orange", 0xffa500},
                                             {"orangered", 0xff4500},
                                             {"orchid", 0xda70d6},
                                             {"palegoldenrod", 0xeee8aa},
                                             {"palegreen", 0x98fb98},
                                             {"paleturquoise", 0xafeeee},
                                             {"palevioletred", 0xdb7093},
                                             {"papayawhip", 0xffefd5},
                                             {"peachpuff", 0xffdab9},
                                             {"peru", 0xcd853f},
                                             {"pink", 0xffc0cb},
                                             {"plum", 0xdda0dd},
                                             {"powderblue", 0xb0e0e6},
                                             {"purple", 0x800080},
                                             {"rebeccapurple", 0x663399},
                                             {"red", 0xff0000},
                                             {"rosybrown", 0xbc8f8f},
                                             {"royalblue", 0x4169e1},
                                             {"saddlebrown", 0x8b4513},
                                             {"salmon", 0xfa8072},
                                             {"sandybrown", 0xf4a460},
                                             {"seagreen", 0x2e8b57},
                                             {"seashell", 0xfff5ee},
                                             {"sienna", 0xa0522d},
                                             {"silver", 0xc0c0c0},
                                             {"skyblue", 0x87ceeb},
                                             {"slateblue", 0x6a5acd},
                                             {"slategray", 0x708090},
                                             {"slategrey", 0x708090},
                                             {"snow", 0xfffafa},
                                             {"springgreen", 0x00ff7f},
                                             {"steelblue", 0x4682b4},
                                             {"tan", 0xd2b48c},
                                             {"teal", 0x008080},
                                             {"thistle", 0xd8bfd8},
                                             {"tomato", 0xff6347},
                                             {"turquoise", 0x40e0d0},
                                             {"violet", 0xee82ee},
                                             {"wheat", 0xf5deb3},
                                             {"white", 0xffffff},
                                             {"whitesmoke", 0xf5f5f5},
                                             {"yellow", 0xffff00},
                                             {"yellowgreen", 0x9acd32}};
static_assert(std::size(colors) == 148);

bool word(View choices, View value) {
    while (!choices.empty()) {
        auto i = choices.find(' ');
        if (choices.substr(0, i) == value) return true;
        if (i == choices.npos) break;
        choices.remove_prefix(i + 1);
    }
    return false;
}

bool keyword(View name, View value) {
    constexpr std::pair<View, View> values[]{
        {"border-collapse", "collapse separate"},
        {"box-sizing", "border-box content-box"},
        {"font-size", "xx-small x-small small medium large x-large xx-large smaller larger"},
        {"font-weight", "normal bold bolder lighter 100 200 300 400 500 600 700 800 900"},
        {"font-style", "normal italic oblique"},
        {"font-variant", "normal small-caps"},
        {"text-align", "left right center justify start end"},
        {"text-decoration-style", "solid double dotted dashed wavy"},
        {"text-transform", "none uppercase lowercase capitalize"},
        {"white-space", "normal pre pre-wrap pre-line nowrap break-spaces"},
        {"word-break", "normal break-all keep-all break-word"},
        {"word-wrap overflow-wrap", "normal break-word anywhere"},
        {"vertical-align", "baseline sub super top text-top middle bottom text-bottom"},
        {"direction", "ltr rtl auto"},
        {"unicode-bidi", "normal embed isolate bidi-override isolate-override plaintext"},
        {"display", "none inline block inline-block flex inline-flex table table-cell table-row "
                    "table-row-group table-header-group table-footer-group table-caption list-item"},
        {"table-layout", "auto fixed"},
        {"list-style-position", "inside outside"},
        {"float", "none left right"},
        {"clear", "none left right both"},
        {"overflow overflow-x overflow-y", "visible hidden clip auto scroll"},
        {"justify-content", "normal start end left right flex-start flex-end center space-between "
                            "space-around space-evenly stretch"},
        {"align-items align-self", "auto normal start end flex-start flex-end center baseline stretch"},
        {"flex-direction", "row column row-reverse column-reverse"},
        {"flex-wrap", "wrap nowrap wrap-reverse"},
        {"visibility", "visible hidden collapse"},
        {"line-height letter-spacing word-spacing gap column-gap row-gap", "normal"},
        {"width height min-width min-height", "auto"},
        {"max-width max-height", "none"}};
    for (auto [names, allowed] : values)
        if (word(names, name)) return word(allowed, value);
    return false;
}

bool borderPart(View name, View value) {
    bool width = parseCssLength(value).has_value() || word("thin medium thick", value);
    bool style = word("solid dashed dotted double groove ridge inset outset none hidden", value);
    if (name.ends_with("-width")) return width;
    if (name.ends_with("-style")) return style;
    if (name.ends_with("-color")) return parseCssColor(value).has_value();
    return width || style || parseCssColor(value).has_value();
}

bool part(View name, View v) {
    if (name.ends_with("radius") || name == "border-spacing") return parseCssLength(v).has_value();
    if (name.starts_with("border")) return borderPart(name, v);
    if (name.starts_with("margin")) return v == "auto" || parseCssLength(v).has_value();
    if (name.starts_with("list-style"))
        return word(
            "none disc circle square decimal lower-alpha upper-alpha lower-roman upper-roman inside outside",
            v);
    if (name.starts_with("text-decoration"))
        return word("none underline line-through overline solid double dotted dashed wavy", v) ||
               parseCssColor(v).has_value();
    return parseCssLength(v).has_value();
}

bool valid(View name, View value) {
    if (value.empty() || value.find_first_of("@:;\\{}<>") != View::npos) return false;
    if (name == "font-family") return value.find_first_of("()") == View::npos;
    if (keyword(name, value)) return true;
    if (name == "opacity") return number(value).has_value();
    if (name == "line-height" && number(value)) return true;
    if (name.ends_with("color") && name != "border-color") return parseCssColor(value).has_value();
    return false;
}

bool edgeProperty(View name) {
    return name.starts_with("padding-") || name.starts_with("margin-") || name.starts_with("border-");
}

bool multi(View name, View value) {
    constexpr View lengths = "width height min-width min-height max-width max-height font-size line-height "
                             "letter-spacing word-spacing text-indent vertical-align column-gap row-gap";
    if (word(lengths, name)) return parseCssLength(value).has_value();
    constexpr View groups = "padding margin border-width border-color border-style gap border-spacing "
                            "border-radius text-decoration text-decoration-line list-style list-style-type";
    bool border = word("border border-left border-right border-top border-bottom", name);
    if (!border && !word(groups, name) && !edgeProperty(name)) return false;
    if (name == "border-collapse") return false;
    auto words = detail::cssWords(value);
    std::size_t limit = border ? 3 : word(groups, name) ? 4 : 1;
    return !words.empty() && words.size() <= limit &&
           std::ranges::all_of(words, [&](View v) { return part(name, v); });
}

View stripImportant(View raw) {
    auto bang = raw.rfind('!');
    if (bang != raw.npos && lower(raw.substr(bang + 1)) == "important")
        return trim(raw.substr(0, bang));
    return trim(raw);
}

void declaration(CssDeclarations& result, View item) {
    auto colon = item.find(':');
    if (colon == item.npos || item.size() > 4096) return;
    auto name = lower(item.substr(0, colon));
    if (std::ranges::find(cssProperties, name) == cssProperties.end()) return;
    if (name == "background") name = "background-color";
    auto raw = stripImportant(item.substr(colon + 1));
    auto value = lower(raw);
    if (value.find('\0') != value.npos) return;
    if (!valid(name, value) && !multi(name, value)) return;
    if (name == "font-family") value = raw;
    result.push_back({std::move(name), std::move(value)});
}
} // namespace

std::vector<View> detail::cssWords(View value) {
    std::vector<View> words;
    while (!value.empty()) {
        auto i = value.find_first_of(spaces);
        auto open = value.find('(');
        if (open < i) {
            auto end = value.find(')', open);
            if (end == value.npos) return {};
            i = end + 1;
        }
        words.push_back(value.substr(0, i));
        if (i == value.npos) break;
        value = trim(value.substr(i));
    }
    return words;
}

std::optional<Color> parseCssColor(View value, Color current) {
    auto s = lower(value);
    if (s == "transparent") return Color{0, 0, 0, 0};
    if (s == "currentcolor") return current;
    if (s.starts_with('#')) return hex(View(s).substr(1));
    if (s.ends_with(')')) return functional(s);
    for (auto [key, n] : colors)
        if (key == s) return rgb(n);
    return {};
}

std::optional<float> parseCssLength(View value, float em, float percentBase) {
    auto s = lower(value);
    const std::pair<View, float> units[] = {
        {"rem", 14.f}, {"em", em},      {"ex", em / 2},          {"ch", em / 2},
        {"px", 1.f},   {"pt", 4.f / 3}, {"%", percentBase / 100}};
    for (auto [suffix, factor] : units) {
        if (!s.ends_with(suffix)) continue;
        auto n = number(View(s).substr(0, s.size() - suffix.size()));
        if (!n || !std::isfinite(*n * factor)) return {};
        return std::clamp(*n * factor, -65536.f, 65536.f);
    }
    if (number(s) == 0.f) return 0.f;
    return {};
}

CssDeclarations parseInlineCss(View source) {
    CssDeclarations result;
    while (!source.empty()) {
        auto i = source.find(';');
        declaration(result, source.substr(0, i));
        if (i == source.npos) break;
        source.remove_prefix(i + 1);
    }
    return result;
}
} // namespace nuski::html
