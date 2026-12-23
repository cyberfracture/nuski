// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/html/canonical_text.h>
#include <nuski/core/unicode_norm.h>
#include <utility>
#include <vector>

namespace nuski::html {
namespace {
using View = std::string_view;

View separator(View tag) {
    if (tag == "img" || tag == "hr") return "\xef\xbf\xbc";
    if (tag == "/p") return "\n\n";
    if (tag == "/td" || tag == "/th") return "\t";
    for (auto key : {"br", "/div", "/blockquote", "/h1", "/h2", "/h3", "/h4", "/h5", "/h6", "/li", "/dt",
                     "/dd", "/pre", "/tr"})
        if (tag == key) return "\n";
    return {};
}

CanonicalQuote result(std::string text, core::Sha256 hash) {
    const auto size = text.size();
    return {std::move(text), size, hash.finalBytes(), hash.finalHex()};
}

// The rich view collapses runs of HTML whitespace and inserts a single
// separator between blocks. Keep byte boundaries into the original proof.
struct Folded {
    std::string text;
    std::vector<std::size_t> positions;

    explicit Folded(View source) {
        bool space = false;
        for (std::size_t i = 0; i < source.size(); ++i) {
            // The view inserts a zero-width break for <wbr>. Keep the original
            // proof offsets if the source also contained literal U+200B.
            if (source.substr(i, 3) == "\xe2\x80\x8b") {
                i += 2;
                continue;
            }
            if (View(" \r\n\t\f").find(source[i]) != View::npos) {
                space = !text.empty();
                continue;
            }
            if (space) append(' ', positions.back() + 1);
            space = false;
            append(source[i], i);
        }
    }
    void append(char c, std::size_t i) {
        positions.push_back(i);
        text += c;
    }
};
} // namespace

void CanonicalText::emit(View bytes) {
    if (bytes.empty()) return;
    hash_.update(bytes);
    text_ += bytes;
}

void CanonicalText::flushEntity() {
    if (entity_ == "&amp;")
        emit("&");
    else if (entity_ == "&lt;")
        emit("<");
    else if (entity_ == "&gt;")
        emit(">");
    else if (entity_ == "&nbsp;")
        emit("\xc2\xa0");
    else
        emit(entity_);
    entity_.clear();
}

void CanonicalText::endTag() {
    if (name_.ends_with('/') && name_.size() > 1) name_.pop_back();
    emit(separator(name_));
    afterPre_ = name_ == "pre";
    name_.clear();
    tag_ = attributes_ = false;
}

static char asciiLower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

void CanonicalText::inTag(char c) {
    if (quote_) {
        if (quote_ == c) quote_ = 0;
    } else if (c == '>')
        endTag();
    else if (c == '"' || c == '\'')
        quote_ = c;
    else if (View(" \t\n\f").find(c) != View::npos)
        attributes_ = true;
    else if (!attributes_ && name_.size() < 16)
        name_ += asciiLower(c);
}

void CanonicalText::consume(char c) {
    if (tag_) return inTag(c);
    if (std::exchange(afterPre_, false) && c == '\n') return;
    if (c == '<' || c == '&') {
        flushEntity();
        if (c == '<')
            tag_ = true;
        else
            entity_ = c;
    } else if (!entity_.empty()) {
        entity_ += c;
        if (c == ';' || entity_.size() >= 6) flushEntity();
    } else
        emit(View(&c, 1));
}

void CanonicalText::update(View bytes) {
    for (char c : bytes) {
        if (std::exchange(cr_, false)) {
            if (c == '\n') {
                consume('\n');
                continue;
            }
            afterPre_ = false;
            consume('\n');
        }
        if (c == '\r')
            cr_ = true;
        else
            consume(c);
    }
}

CanonicalQuote CanonicalText::finish() {
    if (cr_) {
        afterPre_ = false;
        consume('\n');
    }
    flushEntity();
    auto quote = result(std::move(text_), hash_);
    *this = {};
    return quote;
}

CanonicalQuote canonicalQuote(View html) {
    CanonicalText stream;
    stream.update(html);
    return stream.finish();
}

std::optional<CanonicalQuote> canonicalQuoteForSelection(View html, View selection) {
    if (selection.empty() || !core::isValidUtf8(selection)) return {};
    auto full = canonicalQuote(html);
    if (full.text == selection) return full;
    Folded source(full.text), wanted(selection);
    if (wanted.text.empty()) return {};
    if (source.text == wanted.text) return full;
    auto pos = source.text.find(wanted.text);
    if (pos == View::npos) return {};
    auto start = source.positions[pos];
    auto end = source.positions[pos + wanted.text.size() - 1] + 1;
    auto text = full.text.substr(start, end - start);
    core::Sha256 hash;
    hash.update(text);
    return result(std::move(text), hash);
}

} // namespace nuski::html
