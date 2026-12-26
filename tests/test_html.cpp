// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/html/html_view.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/ui_context.h>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <utility>

namespace {
using namespace nuski;
using namespace nuski::html;
using namespace std::string_literals;

void check(bool pass, const char* test, int line) {
    if (pass) return;
    std::cerr << "test_html.cpp:" << line << " failed " << test << '\n';
    std::exit(1);
}
#define CHECK(x) check(bool(x), #x, __LINE__)

void tags() {
    std::set<std::string_view> unique;
    for (auto name : htmlTags) {
        CHECK(unique.insert(name).second);
        auto tag = std::string(name);
        auto doc = parseHtmlFragment("<" + tag + "></" + tag + ">");
        CHECK(doc.body.children.size() == 1);
        CHECK(doc.body.children.front().tag == tag);
        (void)doc.toRichDocument().plainText();
    }
    for (auto tag : {"script"s, "style"s, "title"s, "template"s, "noscript"s}) {
        auto doc = parseHtml("ok<" + tag + "><p>hidden<img src='cid:bad'></p></" + tag + ">!");
        CHECK(doc.plainText() == "ok!");
    }
    CHECK(parseHtml("<!--x--><unknown>&amp;&lt;&gt;&quot;&#39;&apos;&nbsp;&#233;&#x1f600;</unknown>")
              .plainText() == "&<>\"''\xc2\xa0\xc3\xa9\xf0\x9f\x98\x80");
    CHECK(parseHtml("<a href='javascript:alert(1)'>text</a>").blocks[0].spans[0].style.href.empty());
    CHECK(parseHtml("<div><i>x</div></i>y").plainText() == "x\ny");
    CHECK(parseHtml("<pre>\r\nA   B\nC</pre>").plainText() == "A   B\nC");
    CHECK(parseHtmlFragment("\xff").truncated);
    CHECK(parseHtml("a<script>if(a < b){}</script>b").plainText() == "ab");
    CHECK(parseHtml("<template><template>X</template>Y</template>Z").plainText() == "Z");
    CHECK(parseHtml("a<noscript>unclosed").plainText() == "a");
}

void rawText() {
    CHECK(parseHtml("a<script>if(a<b){}</script>b").plainText() == "ab");
    CHECK(parseHtml("<style><!-- body { color: red; } </style><p>Body</p>").plainText() == "Body");
    CHECK(parseHtml("<script>var s = \"<a title='x\";</script><p>Body</p>").plainText() == "Body");
    CHECK(parseHtml("<script>document.write('<script>x');</script><p>Body</p>").plainText() == "Body");
    CHECK(parseHtml("<title/><noscript/><style/><script/><template/>ok").plainText() == "ok");
    CHECK(parseHtml("<title><!--</titleX>hidden</TiTle \t>ok").plainText() == "ok");
    CHECK(parseHtml("<template><noscript></template></NOSCRIPT>hidden</template>ok").plainText() == "ok");
    std::string token(32, 'f');
    std::string prefix = "<script>if(a<b) '<img>';</SCRIPT ><style><!--<img></style>";
    CHECK(injectRemoteImageSources(prefix + "<img>", {{0, token}}) ==
          prefix + "<img src=\"/remote/" + token + "\">");
}

void selfClosingTags() {
    CHECK(parseHtml("<script src=https://example.com/>alert(1)</script><p>Body</p>").plainText() == "Body");
    auto link = parseHtml("<a href=https://example.com/>Click</a>");
    CHECK(link.blocks.at(0).spans.at(0).style.href == "https://example.com/");
    CHECK(parseHtml("<title lang=en /><script src='x'/><style media=\"all\"/>Body").plainText() == "Body");
    CHECK(parseHtml("<script src= />hidden</script>Body").plainText() == "Body");
    CHECK(parseHtml("<template data=a/>hidden</template>Body").plainText() == "Body");
    std::string prefix = "<script src=https://example.com/><img></script>";
    std::string token(32, 'a');
    CHECK(injectRemoteImageSources(prefix + "<img>", {{0, token}}) ==
          prefix + "<img src=\"/remote/" + token + "\">");
}

void implicitEnds() {
    std::string paragraphs;
    for (int i = 0; i < 80; ++i) paragraphs += "<p><b>line";
    auto doc = parseHtmlFragment(paragraphs);
    CHECK(!doc.truncated && doc.body.children.size() == 80);
    CHECK(parseHtml("<p>one<div>two</div>three").plainText() == "one\ntwo\nthree");
    auto list = parseHtmlFragment("<ul><li>one<ol><li>nested<li>nested</ol><li>two</ul>");
    auto& items = list.body.children.at(0).children;
    CHECK(items.size() == 2 && items[0].children.at(1).children.size() == 2);
    CHECK(parseHtml("<table><tr><td>A<td>B</table>").plainText() == "A\tB");
    CHECK(parseHtml("<table><tr><th>A<th>B<tr><td>C<td>D</table>").plainText() == "A\tB\nC\tD");
    auto nested = parseHtml("<table><tr><td><table><tr><td>A</table><td>B</table>");
    CHECK(nested.blocks.at(0).children.at(0).table.rows.at(0).cells.size() == 2);
    auto sections = parseHtml("<table><thead><tr><th>A<tbody><tr><td>B<tfoot><tr><td>C</table>");
    auto& rows = sections.blocks.at(0).children.at(0).table.rows;
    CHECK(rows.size() == 3 && rows[0].isHeader && !rows[1].isHeader && !rows[2].isHeader);
    auto outer = parseHtmlFragment("<ul><li><table><tr><td><li>inside</table><li>outside</ul>");
    auto& siblings = outer.body.children.at(0).children;
    CHECK(siblings.size() == 2);
    auto& table = siblings.at(0).children.at(0);
    CHECK(table.children.at(0).children.at(0).children.at(0).tag == "li");
}

void limits() {
    std::string deep;
    for (int i = 0; i < 100; ++i) deep += "<div>";
    auto d = parseHtmlFragment(deep);
    CHECK(d.truncated);
    (void)d.toRichDocument().plainText();
    std::string wide = "<table><tr>";
    for (int i = 0; i < 10001; ++i) wide += "<td colspan=10000></td>";
    auto w = parseHtmlFragment(wide);
    CHECK(w.truncated);
    auto doc = w.toRichDocument();
    CHECK(doc.textBlocks().size() == 10000);
}

void vocabulary() {
    constexpr std::string_view declarations[] = {"color:red",
                                                 "background:blue",
                                                 "background-color:green",
                                                 "text-decoration-color:#aaa",
                                                 "border-top-color:red",
                                                 "border-right-color:red",
                                                 "border-bottom-color:red",
                                                 "border-left-color:red",
                                                 "border-color:red",
                                                 "border:1px",
                                                 "border-top:1px",
                                                 "border-right:1px",
                                                 "border-bottom:1px",
                                                 "border-left:1px",
                                                 "border-width:1px",
                                                 "border-top-width:1px",
                                                 "border-right-width:1px",
                                                 "border-bottom-width:1px",
                                                 "border-left-width:1px",
                                                 "border-style:solid",
                                                 "border-top-style:dotted",
                                                 "border-right-style:dashed",
                                                 "border-bottom-style:none",
                                                 "border-left-style:solid",
                                                 "border-collapse:collapse",
                                                 "border-spacing:0",
                                                 "border-radius:3px",
                                                 "border-top-left-radius:3px",
                                                 "border-top-right-radius:3px",
                                                 "border-bottom-left-radius:3px",
                                                 "border-bottom-right-radius:3px",
                                                 "padding:0",
                                                 "padding-top:0",
                                                 "padding-right:0",
                                                 "padding-bottom:0",
                                                 "padding-left:0",
                                                 "margin:auto",
                                                 "margin-top:0",
                                                 "margin-right:0",
                                                 "margin-bottom:0",
                                                 "margin-left:0",
                                                 "width:100%",
                                                 "height:auto",
                                                 "min-width:0",
                                                 "min-height:0",
                                                 "max-width:none",
                                                 "max-height:10em",
                                                 "box-sizing:border-box",
                                                 "font-family:serif",
                                                 "font-size:large",
                                                 "font-weight:bold",
                                                 "font-style:italic",
                                                 "font-variant:small-caps",
                                                 "line-height:1.5",
                                                 "letter-spacing:1px",
                                                 "word-spacing:1px",
                                                 "text-align:justify",
                                                 "text-decoration:underline",
                                                 "text-decoration-line:line-through",
                                                 "text-decoration-style:dashed",
                                                 "text-transform:capitalize",
                                                 "text-indent:2em",
                                                 "white-space:pre-wrap",
                                                 "word-break:keep-all",
                                                 "word-wrap:break-word",
                                                 "overflow-wrap:anywhere",
                                                 "vertical-align:middle",
                                                 "direction:rtl",
                                                 "unicode-bidi:isolate",
                                                 "display:flex",
                                                 "table-layout:fixed",
                                                 "list-style:disc",
                                                 "list-style-type:circle",
                                                 "list-style-position:inside",
                                                 "float:left",
                                                 "clear:both",
                                                 "overflow:hidden",
                                                 "overflow-x:auto",
                                                 "overflow-y:scroll",
                                                 "opacity:.5",
                                                 "justify-content:space-between",
                                                 "align-items:center",
                                                 "align-self:auto",
                                                 "flex-direction:column",
                                                 "flex-wrap:wrap",
                                                 "gap:1px",
                                                 "column-gap:1px",
                                                 "row-gap:1px",
                                                 "visibility:hidden"};
    std::set<std::string> emitted;
    for (auto declaration : declarations) {
        auto parsed = parseInlineCss(declaration);
        CHECK(parsed.size() == 1);
        emitted.insert(parsed.front().property);
    }
    CHECK(emitted.size() == 88);
    CHECK(!emitted.contains("background"));
    for (auto property : cssProperties) {
        auto key = std::string(property);
        CHECK(parseInlineCss(key + ":url(https://example.com)").empty());
        CHECK(parseInlineCss(key + ":ExPrEsSiOn(alert(0))").empty());
        CHECK(parseInlineCss(key + ":javascript:alert(1)").empty());
    }
}

void css() {
    CHECK((parseCssColor("#abcd") == Color{170, 187, 204, 221}));
    CHECK((parseCssColor("#01020304") == Color{1, 2, 3, 4}));
    CHECK(parseCssColor("rebeccapurple") == parseCssColor("#639"));
    CHECK(parseCssColor("hsl(120 100% 50% / 50%)") == parseCssColor("rgba(0,255,0,.5)"));
    CHECK(parseCssColor("hsla(240,100%,50%,1)") == parseCssColor("rgb(0 0 255)"));
    CHECK(parseCssColor("transparent")->a == 0);
    CHECK(!parseCssColor("rgb(1,,3)"));
    CHECK(parseCssLength("12pt") == 16);
    CHECK(parseCssLength("50%", 14, 80) == 40);
    CHECK(parseCssLength("2rem", 22) == 28);
    CHECK(parseCssLength("0.5px") == 0.5f);
    CHECK(parseCssLength("+1.25e1px") == 12.5f);
    CHECK(!parseCssLength("1e+px"));
    CHECK(parseCssLength("3ch", 10) == 15);
    CHECK(!parseCssLength("12"));
    auto v = parseInlineCss(
        "background:red;unknown:foo;position:absolute; "
        "background:url(http://"
        "x);color:expression(x);font-family:javascript:bad;@import:x;width:calc(50%);border:1px solid blue");
    CHECK(v.size() == 2);
    CHECK(v[0].property == "background-color");
    CHECK(v[1].property == "border");
    auto important = parseInlineCss("color:red!important; font-family:My Font ! IMPORTANT ;"
                                    "background:url(bad)!important;gap:!important; width:5px !important x");
    CHECK(important.size() == 2);
    CHECK(important[0].value == "red" && important[1].value == "My Font");
    HtmlDocument malformed;
    malformed.body.style = {{"gap", ""}, {"column-gap", "("}, {"border-spacing", ""}};
    CHECK(malformed.toRichDocument().blocks.at(0).style.flexGap == 0);
    auto doc = parseHtml("<div style='border:thin solid;border-right:medium solid;border-bottom:thick solid'>x</div>");
    const auto& borders = doc.blocks.at(0).children.at(0).style.borders;
    CHECK(borders.top.thickness() == 1.f);
    CHECK(borders.right.thickness() == 3.f);
    CHECK(borders.bottom.thickness() == 5.f);
}

void presentation() {
    auto doc =
        parseHtml("<div align=center dir=rtl style='float:left;display:flex;gap:3px;border:2px dashed rgb(1 "
                  "2 3);padding:1px 2px 3px'>"
                  "<font size='+1' color='blue' face='serif'>text</font></div>"
                  "<table cellpadding=5 cellspacing=3 width=80% style='table-layout:fixed'><thead><tr><th "
                  "colspan=2 rowspan=2 bgcolor=#fff>head</th></tr></thead></table>"
                  "<blockquote>quote</blockquote>");
    auto& root = doc.blocks[0];
    CHECK(root.style.margins.left == 12);
    auto& row = root.children.at(0);
    CHECK(row.style.flexRow && row.style.flexGap == 3);
    CHECK(row.style.floatMode == richtext::FloatMode::Left);
    CHECK(row.style.align == richtext::TextAlign::Center);
    CHECK(row.style.direction == gfx::BidiDirection::Rtl);
    CHECK(row.style.borders.right.thickness() == 2);
    CHECK((row.style.borders.bottom.color == Color{1, 2, 3}));
    CHECK(row.style.padding.left == 2 && row.style.padding.bottom == 3);
    CHECK(row.spans.at(0).style.fontSizePx == 18);
    auto& table = root.children.at(1);
    CHECK(table.style.widthPercent == 80);
    CHECK(table.table.fixedLayout && table.table.borderCollapse);
    CHECK(table.table.cellSpacing == 3);
    auto& head = table.table.rows.at(0);
    CHECK(head.isHeader);
    CHECK(head.cells.at(0).colSpan == 2 && head.cells[0].rowSpan == 2);
    CHECK(head.cells[0].style.padding.top == 5);
    CHECK(root.children.at(2).style.borders.left.width == 2);
    CHECK(root.children.at(2).style.margins.left == 14);
    CHECK(root.children.at(2).style.padding.left == 14);
    CHECK(root.children.at(2).kind == richtext::BlockKind::Container);
}

Color ink(const richtext::RichDocument& doc, std::string_view word) {
    for (auto p : doc.textBlocks())
        for (auto& span : p.block->spans) {
            if (std::string_view(p.block->text).substr(span.start, span.length).find(word) != word.npos)
                return span.style.foreground.value();
        }
    CHECK(false);
    return {};
}

void appearance() {
    auto theme = themeTokens(Theme::Midnight);
    auto d = parseHtml(
        "<div style='background:#111;color:#101010'>dark<span style='background:#fff'>card</span></div>"
        "<p>hello<br>-- <br>signed <a href='mailto:a@b'>link</a></p>"
        "<blockquote>quoted<br>--<br>old</blockquote>after"
        "<div class='moz-signature'>explicit</div><div data-caduria-signature=1>marked</div>",
        {theme, true});
    CHECK(ink(d, "dark") == theme.text);
    CHECK((ink(d, "card") == Color{16, 16, 16}));
    CHECK(ink(d, "hello") == theme.text);
    CHECK(ink(d, "signed") == theme.textMuted);
    CHECK(ink(d, "link") == theme.link);
    CHECK(ink(d, "quoted") == theme.text);
    CHECK(ink(d, "old") == theme.textMuted);
    CHECK(ink(d, "after") == theme.text);
    CHECK(ink(d, "explicit") == theme.textMuted);
    CHECK(ink(d, "marked") == theme.textMuted);
    CHECK(ink(parseHtml("--<br>" + std::string(4097, 'z')), "zz") == themeTokens().text);
    CHECK(ink(parseHtml("<pre>--\n" + std::string(20, '\n') + "z</pre>"), "z") == themeTokens().text);
}

void contrastCards() {
    auto theme = themeTokens(Theme::Midnight);
    auto d = parseHtml("<div style='background:white'>reader<br>-- <br>signed</div>"
                       "<blockquote><div style='background:white' class='signature'>marked</div></blockquote>"
                       "<span style='color:#003399;background:#111'>outer"
                       "<div style='background:#fff'>inner</div>outer2</span>", {theme, true});
    const Color cardInk{31, 35, 40};
    CHECK(ink(d, "reader") == cardInk);
    CHECK(ink(d, "signed") == cardInk);
    CHECK(ink(d, "marked") == cardInk);
    CHECK(ink(d, "outer") == theme.text);
    CHECK((ink(d, "inner") == Color{0, 51, 153}));
    CHECK(ink(d, "outer2") == theme.text);
    for (auto part : d.textBlocks())
        if (part.block->text == "inner") CHECK(!part.block->spans.at(0).style.background);
}

void tableBackgrounds() {
    const HtmlAppearance dark{themeTokens(Theme::Midnight), true};
    const Color white{255, 255, 255};
    for (auto markup : {"<table><tr bgcolor='#fff'><td>Hello</td></tr></table>",
                        "<table><tbody style='background:#fff'><tr><td>Hello</td></tr></tbody></table>",
                        "<table><thead bgcolor='#fff'><tr><th>Hello</th></tr></thead></table>",
                        "<table><tfoot bgcolor='#fff'><tr><td>Hello</td></tr></tfoot></table>"}) {
        auto doc = parseHtml(markup, dark);
        auto& cell = doc.blocks.at(0).children.at(0).table.rows.at(0).cells.at(0);
        CHECK(cell.style.background == white);
        CHECK(contrast(ink(doc, "Hello"), *cell.style.background) >= 4.5);
    }
    auto doc = parseHtml("<table bgcolor='#111'><tbody bgcolor='#fff'><tr bgcolor='#0008'>"
                         "<td bgcolor='#f008'>A<td>B<tbody><tr><td>C</table>");
    auto& rows = doc.blocks.at(0).children.at(0).table.rows;
    auto rowColor = blend({0, 0, 0, 136}, white);
    CHECK(rows.at(0).cells.at(0).style.background == blend({255, 0, 0, 136}, rowColor));
    CHECK(rows.at(0).cells.at(1).style.background == rowColor);
    CHECK(!rows.at(1).cells.at(0).style.background);
}

void signatureBoundaries() {
    auto theme = themeTokens();
    std::string tail;
    for (int i = 0; i < 20; ++i) tail += "<p>line</p>";
    std::string bare = "<p>Intro</p><p>\n  --\n</p>";
    CHECK(ink(parseHtml(bare + tail), "line") == theme.textMuted);
    for (int i = 0; i < 10; ++i) tail += "<p>line</p>";
    CHECK(ink(parseHtml(bare + tail), "line") == theme.text);
    CHECK(ink(parseHtml("Intro<br>\r\n  --\r\n  <br>" + tail), "line") == theme.text);
    CHECK(ink(parseHtml("<div>\n  Hello\n  <br>\n  -- \n  <br>\n  Alice\n</div>" + tail), "Alice") ==
          theme.textMuted);
    CHECK(ink(parseHtml(bare + std::string(4097, 'x')), "xx") == theme.text);
    CHECK(ink(parseHtml("<span style='display:none'>-- </span><br>visible"), "visible") == theme.text);
    CHECK(ink(parseHtml("<div style='display:none'><p>-- </p></div>visible"), "visible") == theme.text);
    CHECK(ink(parseHtml("<span style='display:none;display:inline'>-- </span><br>visible"), "visible") ==
          theme.textMuted);
}

void signatureSpace() {
    auto theme = themeTokens();
    auto prose = parseHtml("<p>See below\n--\nimportant details</p>");
    CHECK(ink(prose, "important") == theme.text);
    auto indented = parseHtml("<div>\n  Hello\n  <br>\n  -- \n  <br>\n  Alice\n</div>");
    CHECK(ink(indented, "Hello") == theme.text);
    CHECK(ink(indented, "Alice") == theme.textMuted);
    auto split = parseHtml("<div>\t <b>-</b>-\t    <br>Bob</div>");
    CHECK(ink(split, "Bob") == theme.textMuted);
    auto pre = parseHtml("A   B<span style='white-space:pre-wrap'>\ntext\n--\nCarol</span>");
    CHECK(ink(pre, "text") == theme.text);
    CHECK(ink(pre, "Carol") == theme.textMuted);
    CHECK(ink(parseHtml("<pre>hello\n  -- \nDan</pre>"), "Dan") == theme.text);
    std::string tail;
    for (int i = 0; i < 4096; ++i) tail += "\xe4\xb8\x80";
    CHECK(ink(parseHtml("<div>--<br>" + tail + "</div>"), tail) == theme.textMuted);
    CHECK(ink(parseHtml("<div>--<br>" + tail + "x</div>"), tail) == theme.text);
    CHECK(ink(parseHtml("<pre>--\n" + std::string(19, '\n') + "end</pre>"), "end") == theme.textMuted);
}

void quote() {
    std::string html =
        "A&amp;&lt;&gt;&nbsp;<br><p title='x > y'>B</p><pre>\r\nC\rD</pre><td></td><th>E</th></tr><img><hr>";
    for (unsigned step : {1, 2, 7, 64, 4096}) {
        CanonicalText stream;
        for (std::size_t i = 0; i < html.size(); i += step)
            stream.update(std::string_view(html).substr(i, step));
        auto q = stream.finish();
        CHECK(q.text == "A&<>\xc2\xa0\nB\n\nC\nD\n\tE\t\n\xef\xbf\xbc\xef\xbf\xbc");
        CHECK(q.length == q.text.size());
        CHECK(q.sha256Hex == "84ee1e8074b7c4b57bffe101d71c7ce54ac96891f48470aedc813c20b8160028");
        CHECK(q.sha256 == canonicalQuote(html).sha256);
    }
    CHECK(canonicalQuoteForSelection(html, "B\nC")->text == "B\n\nC");
    CHECK(!canonicalQuoteForSelection(html, "forged"));
    CHECK(!canonicalQuoteForSelection(html, ""));
    CHECK(canonicalQuote("<pre>\rX\r").text == "\nX\n");
    CHECK(canonicalQuote("<pre>\n\nX</pre>").text == "\nX\n");
    CHECK(canonicalQuote("<section>A</section></footer></center></caption>").text == "A");
    CHECK(canonicalQuote("</h1></h6></div></blockquote></li></dt></dd>").text == std::string(7, '\n'));
}

gfx::Image pixel() { return {1, 1, {233, 11, 31, 255}}; }

void capabilities() {
    std::string token(32, 'b');
    auto html =
        injectRemoteImageSources("<script><img></script><img src='http://bad'><img alt='>'>", {{1, token}});
    CHECK(html.find("/remote/" + token) != html.npos);
    CHECK(!allowedImageSource("/remote/" + std::string(32, 'A')));
    CHECK(!allowedImageSource("/cid/../file"));
    CHECK(!allowedImageSource("file:///test"));
    CHECK(allowedImageSource("/cid/a%40b"));
    HtmlView view;
    std::vector<std::string> keys;
    view.setImageProvider([&](auto generation, auto key) {
        keys.emplace_back(key);
        CHECK(view.deliverImage(generation, key, pixel()));
    });
    view.setHtml(html + "<img src=cid:yes><img src='cid:yes'>");
    CHECK((keys == std::vector<std::string>{"/remote/" + token, "cid:yes"}));
    auto old = view.generation();
    CHECK(!view.deliverImage(old, "cid:other", pixel()));
    view.setHtml("new");
    CHECK(!view.deliverImage(old, "cid:yes", pixel()));
    int calls = 0;
    view.setImageProvider([&](auto, auto) {
        ++calls;
        view.setHtml("replaced");
    });
    view.setHtml("<img src=cid:a><img src=cid:b>");
    CHECK(calls == 1 && view.document().plainText() == "replaced");
    view.setHtml(
        "text<script>discarded</script><img style='display:none;visibility:visible' src=cid:hidden>");
    CHECK(calls == 1);
    view.selectAll();
    CHECK(!view.selectedCanonicalQuote());
}

void linksAndMode(ui::UiContext& ctx) {
    HtmlView view;
    gfx::DrawList list;
    ctx.theme = themeTokens(Theme::Midnight);
    view.setHtml("<a href='mailto:a@b'>Link</a><p style='color:#003399'>message</p>");
    ctx.RenderFrame(view, list, 300, 120);
    CHECK(ink(view.document(), "message") == ctx.theme.text);
    view.setDarkMode(false);
    CHECK((ink(view.document(), "message") == Color{0, 51, 153}));
    view.setDarkMode(true);
    CHECK(ink(view.document(), "message") == ctx.theme.text);
    view.setDarkMode(std::nullopt);
    std::string hovered, activated;
    view.keep(view.linkHovered.connect([&](std::string s) { hovered = s; }));
    view.keep(view.linkActivated.connect([&](std::string s) { activated = s; }));
    auto box = view.layout().runs().at(0).rect;
    window::PointerButtonEvent button{box.x + 1, box.y + 1, window::MouseButton::Left, true};
    view.onMove({button.x, button.y}, ctx);
    CHECK(hovered == "mailto:a@b");
    view.onPointer(button, ctx);
    button.pressed = false;
    CHECK(view.onPointer(button, ctx));
    CHECK(activated == hovered);
    view.onMove({290, 100}, ctx);
    CHECK(hovered.empty());
}

void reflow(ui::UiContext& ctx) {
    HtmlView view;
    gfx::DrawList list;
    std::string gap;
    for (int i = 0; i < 12; ++i) gap += "<p>line</p>";
    view.setHtml("<p>hit</p>" + gap + "<p>hit<wbr>word</p>" + gap + "<p>hit</p><img src=cid:x>");
    ctx.RenderFrame(view, list, 300, 90);
    view.selectAll();
    auto full = view.selectedCanonicalQuote();
    CHECK(full && full->text.find("hitword\n\n") != std::string::npos);
    view.setFindQuery("hit");
    CHECK(view.nextFindMatch());
    float offset = view.scrollOffset().y;
    CHECK(offset > 0);
    auto rect = view.findMatches().at(1).rects.at(0);
    float y = rect.y + rect.height / 2 - offset;
    view.onPointer({rect.x, y, window::MouseButton::Left, true}, ctx);
    view.onMove({260, y}, ctx);
    auto partial = view.selectedCanonicalQuote();
    CHECK(partial && partial->text == "hitword");
    auto verify = [&](float width) {
        ctx.RenderFrame(view, list, width, 90);
        CHECK(view.states.pressed);
        CHECK(view.scrollOffset().y == offset);
        CHECK(view.findMatches().size() == 3);
        CHECK(view.selectedPlainText() == "hit\xe2\x80\x8bword");
    };
    CHECK(view.deliverImage(view.generation(), "cid:x", pixel()));
    verify(300);
    view.setZoom(1.25f);
    verify(300);
    verify(260);
    ctx.theme = themeTokens(Theme::Daylight);
    verify(260);
    CHECK(view.prevFindMatch());
    CHECK(view.scrollOffset().y == 0);
    view.onMove({0, 0}, ctx);
    CHECK(view.selectedPlainText().starts_with("hit\n"));
    view.setHtml("<p>new</p>");
    CHECK(!view.states.pressed && view.selectedPlainText().empty());
    CHECK(!view.onPointer({0, 0, window::MouseButton::Left, false}, ctx));
    CHECK(view.findMatches().empty());
}

void positions(ui::UiContext& ctx) {
    richtext::DocumentView view(parseHtml("<p>ab</p>"));
    gfx::DrawList list;
    ctx.RenderFrame(view, list, 300, 120);
    view.selectAll();
    view.updateDocument(parseHtml("<p>a\xc3\xa9z</p>"));
    CHECK(view.selectedPlainText() == "a");
    view.updateDocument(parseHtml("<p>abcd</p><p>more</p>"));
    CHECK(view.selectedPlainText() == "a");
    view.selectAll();
    view.updateDocument(parseHtml("short"));
    CHECK(view.selectedPlainText() == "short");
    view.updateDocument({});
    CHECK(view.selectedPlainText().empty());
    view.updateDocument(parseHtml("more"));
    CHECK(view.selectedPlainText().empty());
}

void noInPaintRepaintAndNestedTables(ui::UiContext& ctx) {
    EventLoop loop;
    window::WindowConfig cfg;
    cfg.width = 600;
    cfg.height = 400;
    auto window = window::Window::createHeadless(cfg, loop);
    int paints = 0;
    window->setEventCallback([&](const window::InputEvent& ev) {
        if (std::holds_alternative<window::PaintEvent>(ev)) ++paints;
    });
    ctx.window = window.get();
    HtmlView view;
    std::string html = "<html><body>";
    for (int d = 0; d < 6; ++d) html += "<table width=\"100%\"><tr><td>";
    html += "<table width=\"100%\" border=\"1\">";
    for (int i = 0; i < 20; ++i)
        html += "<tr><td><b>Row " + std::to_string(i) + "</b></td><td>Repeated newsletter body text.</td></tr>";
    html += "</table>";
    for (int d = 0; d < 6; ++d) html += "</td></tr></table>";
    html += "</body></html>";
    view.setHtml(html);
    gfx::DrawList list;
    ctx.RenderFrame(view, list, 600, 400);
    loop.pumpNonBlocking();
    paints = 0;
    ctx.RenderFrame(view, list, 480, 400);
    ctx.RenderFrame(view, list, 540, 400);
    loop.pumpNonBlocking();
    CHECK(paints == 0);
    const auto baseline = richtext::RichLayoutEngine::layout(view.document(), ctx.glyphs.fonts, 540.f, 14.f, 1.f);
    CHECK(view.layout().lines().size() == baseline.lines().size());
    CHECK(std::abs(view.layout().height() - baseline.height()) < 0.5f);
    // Viewport-percentage CSS still reflows without scheduling an extra frame during paint.
    view.setHtml("<div style='padding:5%'><p>Percent padded paragraph text.</p></div>");
    ctx.RenderFrame(view, list, 600, 400);
    const float xWide = view.layout().runs().front().rect.x;
    loop.pumpNonBlocking();
    paints = 0;
    ctx.RenderFrame(view, list, 400, 400);
    loop.pumpNonBlocking();
    CHECK(paints == 0);
    CHECK(view.layout().runs().front().rect.x < xWide - 8.f);
    ctx.window = nullptr;
}

void render() {
    auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    CHECK(face);
    ui::UiContext ctx(*face);
    HtmlView view;
    view.setImageProvider(
        [&](auto generation, auto key) { CHECK(view.deliverImage(generation, key, pixel())); });
    view.setHtml("<img src=cid:test width=20 height=20><p>hello</p>");
    view.setFindQuery("hello");
    gfx::DrawList list;
    ctx.RenderFrame(view, list, 300, 200);
    CHECK(view.findMatches().size() == 1);
    gfx::SoftwareBackend sw;
    CHECK(sw.resize(300, 200, gfx::FramebufferFormat::RGBA8));
    sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
    auto rect = view.layout().runs().front().rect;
    auto offset = 4 * (unsigned(rect.y + 10) * 300 + unsigned(rect.x + 10));
    CHECK(sw.pixels()[offset] == 233 && sw.pixels()[offset + 1] == 11);
    view.selectAll();
    CHECK(view.selectedCanonicalQuote()->text == "\xef\xbf\xbchello\n\n");
    ctx.theme = themeTokens(Theme::Midnight);
    view.setZoom(1.25f);
    ctx.RenderFrame(view, list, 300, 200);
    CHECK(ink(view.document(), "hello") == ctx.theme.text);
    pdf::PdfDocument pdf;
    pdf.setCompressStreams(false);
    CHECK(pdf.registerTrueTypeFontFile("Nuski", NUSKI_TEST_FONT));
    view.exportToPdf(pdf);
    CHECK(pdf.pageCount() == 1);
    auto bytes = pdf.finalize();
    std::string stream(bytes.begin(), bytes.end());
    // Daylight text #161d2f in the PDF's four-decimal RGB notation.
    CHECK(stream.find("0.0863 0.1137 0.1843 rg") != stream.npos);
    CHECK(ink(view.document(), "hello") == ctx.theme.text);
    view.setHtml("<img src=cid:wide>");
    CHECK(view.deliverImage(view.generation(), "cid:wide", {500, 1, std::vector<std::uint8_t>(2000, 255)}));
    CHECK(view.layout().runs().at(0).rect.width == 216);
    ctx.RenderFrame(view, list, 300, 200);
    CHECK(view.layout().runs().front().rect.width == 216);
    linksAndMode(ctx);
    reflow(ctx);
    positions(ctx);
    noInPaintRepaintAndNestedTables(ctx);
}
} // namespace

int main() {
    tags();
    rawText();
    selfClosingTags();
    implicitEnds();
    limits();
    vocabulary();
    css();
    presentation();
    appearance();
    contrastCards();
    tableBackgrounds();
    signatureBoundaries();
    signatureSpace();
    quote();
    capabilities();
    render();
}
