// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/html/html_document.h>
#include <algorithm>

namespace nuski::html {
namespace {
using View = std::string_view;

bool block(View tag) {
    for (auto s : {"blockquote", "div",    "p",  "pre", "li", "dt", "dd", "tr", "td",     "th",
                   "section",    "footer", "h1", "h2",  "h3", "h4", "h5", "h6", "center", "caption"})
        if (tag == s) return true;
    return false;
}

std::size_t units(View tail) {
    std::size_t count = 0;
    for (unsigned char c : tail) {
        if ((c & 0xc0) != 0x80) ++count;
        if (c >= 0xf0) ++count;
        if (count > 4096) break;
    }
    return count;
}

bool bareTail(View tail) {
    if (tail.ends_with('\n')) tail.remove_suffix(1);
    if (tail.size() > 4096 * 3 || tail.find_first_not_of(" \t\r\n\f") == tail.npos) return false;
    if (units(tail) > 4096) return false;
    return std::ranges::count(tail, '\n') < 20;
}

std::size_t delimiter(View s) {
    std::size_t bare = s.npos;
    for (std::size_t start = 0; start < s.size();) {
        auto end = s.find('\n', start);
        if (end == s.npos) break;
        auto line = s.substr(start, end - start);
        if (line == "-- ") return start;
        if (line == "--" && bare == s.npos && bareTail(s.substr(end + 1))) bare = start;
        start = end + 1;
    }
    return bare;
}

bool preservesSpace(const HtmlNode& n, bool inherited) {
    if (n.tag == "pre") inherited = true;
    for (const auto& [property, value] : n.style)
        if (property == "white-space") inherited = value.starts_with("pre") || value == "break-spaces";
    return inherited;
}

bool displayNone(const HtmlNode& n) {
    for (auto it = n.style.rbegin(); it != n.style.rend(); ++it)
        if (it->property == "display") return it->value == "none";
    return false;
}

struct Section {
    struct Part {
        HtmlNode* node;
        std::size_t pos;
        bool preserve;
    };
    std::string text;
    std::vector<Part> nodes;
    char pendingSpace{};

    void flush() {
        auto start = delimiter(text);
        for (auto [node, pos, preserve] : nodes) {
            // Only preserved text can contain a line break within a node.
            // Its byte offsets still match the original, even after folded nodes.
            node->signatureStart = View::npos;
            if (start <= pos) node->signatureStart = 0;
            else if (preserve && start - pos < node->text.size()) node->signatureStart = start - pos;
        }
        text.clear();
        nodes.clear();
        pendingSpace = 0;
    }
    void space(bool trailing) {
        // Only a literal space immediately after "--" makes a primary delimiter.
        // Indentation after a source newline must still obey the bare-tail limits.
        if (pendingSpace && (!trailing || (pendingSpace == ' ' && text.ends_with("--")))) text += ' ';
        pendingSpace = 0;
    }
    void boundary(bool force = false) {
        space(true);
        if (force || (!text.empty() && text.back() != '\n')) text += '\n';
    }
    void append(HtmlNode& n, bool preserve) {
        if (preserve && !n.text.empty()) space(n.text.front() == '\n');
        nodes.push_back({&n, text.size(), preserve});
        if (preserve) {
            text += n.text;
            return;
        }
        for (char c : n.text) {
            if (View(" \t\r\n\f").find(c) == View::npos) {
                space(false);
                text += c;
            } else if (!pendingSpace && !text.empty() && text.back() != '\n' && text.back() != ' ')
                pendingSpace = c;
        }
    }
    void visit(HtmlNode& n, bool preserve = false) {
        if (displayNone(n)) return;
        if (n.tag == "blockquote") flush();
        if (block(n.tag)) boundary();
        preserve = preservesSpace(n, preserve);
        if (n.tag.empty()) append(n, preserve);
        if (n.tag == "br") boundary(true);
        for (auto& child : n.children) visit(child, preserve);
        if (block(n.tag)) boundary();
        if (n.tag == "blockquote") flush();
    }
};
} // namespace

void HtmlAppearance::markSignatures(HtmlNode& body) const {
    Section section;
    section.visit(body);
    section.flush();
}

Color HtmlAppearance::guardContrast(Color fg, Color bg, bool inheritedReader) const {
    if (!darkMode) return fg;
    double current = contrast(blend(fg, bg), bg);
    if (current >= ((inheritedReader || relativeLuminance(bg) < .2) ? 4.5 : 3.0)) return fg;
    Color card{31, 35, 40, 255};
    auto best = contrast(card, bg) > contrast(theme.text, bg) ? card : theme.text;
    return contrast(best, bg) > current + .5 ? best : fg;
}

} // namespace nuski::html
