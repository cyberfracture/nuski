// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/json.h"
#include "float_chars.h"

#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace nuski::core {
namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }

int hexDigit(char c) {
    if (digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void appendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
        return;
    }
    const unsigned extra = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
    constexpr std::array prefix{0u, 0xC0u, 0xE0u, 0xF0u};
    out += static_cast<char>(prefix[extra] | (cp >> (extra * 6)));
    for (unsigned i = extra; i > 0; --i)
        out += static_cast<char>(0x80 | ((cp >> ((i - 1) * 6)) & 0x3F));
}

bool surrogate(unsigned cp) { return cp >= 0xD800 && cp <= 0xDFFF; }

std::size_t utf8SequenceSize(unsigned char lead) {
    if (lead < 0x80) return 1;
    if (lead < 0xC2 || lead > 0xF4) return 0;
    if (lead < 0xE0) return 2;
    return lead < 0xF0 ? 3 : 4;
}

std::size_t utf8Size(std::string_view bytes) {
    const auto lead = static_cast<unsigned char>(bytes.front());
    const auto size = utf8SequenceSize(lead);
    if (size <= 1) return size;
    if (bytes.size() < size) return 0;
    unsigned cp = lead & (0x7Fu >> size);
    for (std::size_t i = 1; i < size; ++i) {
        const auto byte = static_cast<unsigned char>(bytes[i]);
        if ((byte & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (byte & 0x3F);
    }
    constexpr std::array minimum{0u, 0u, 0x80u, 0x800u, 0x10000u};
    return cp >= minimum[size] && cp <= 0x10FFFF && !surrogate(cp) ? size : 0;
}

class Parser {
public:
    Parser(std::string_view text, JsonParseOptions options) : text_(text), options_(options) {}

    JsonValue parse() {
        auto value = parseValue(0);
        skipSpace();
        if (pos_ != text_.size()) fail("Unexpected data after JSON value");
        return value;
    }

private:
    [[noreturn]] void fail(const char* message) const {
        ParseError error{message};
        bool afterCarriageReturn = false;
        for (char c : text_.substr(0, pos_)) {
            if (c == '\r' || (c == '\n' && !afterCarriageReturn)) {
                ++error.line;
                error.column = 1;
            } else if (c != '\n') {
                ++error.column;
            }
            afterCarriageReturn = c == '\r';
        }
        throw error;
    }

    char peek() const { return pos_ < text_.size() ? text_[pos_] : '\0'; }

    bool take(char c) {
        if (peek() != c) return false;
        ++pos_;
        return true;
    }

    void skipSpace() {
        while (std::string_view(" \t\r\n").find(peek()) != std::string_view::npos) ++pos_;
    }

    JsonValue literal(std::string_view word, JsonValue value) {
        if (!text_.substr(pos_).starts_with(word)) fail("Invalid JSON literal");
        pos_ += word.size();
        return value;
    }

    JsonValue parseValue(std::size_t depth) {
        skipSpace();
        switch (peek()) {
        case 'n': return literal("null", nullptr);
        case 't': return literal("true", true);
        case 'f': return literal("false", false);
        case '"': return string();
        case '[': return array(depth);
        case '{': return object(depth);
        default: return number();
        }
    }

    JsonValue array(std::size_t depth) {
        if (depth >= options_.maxDepth) fail("Maximum JSON nesting depth exceeded");
        ++pos_;
        skipSpace();
        JsonValue::Array values;
        if (take(']')) return values;
        do {
            values.push_back(parseValue(depth + 1));
            skipSpace();
            if (take(']')) return values;
        } while (take(','));
        fail("Expected ',' or ']' in array");
    }

    void insertObjectValue(JsonValue::Object& values, std::string key, JsonValue value) {
        if (options_.rejectDuplicateKeys && values.contains(key)) {
            fail("Duplicate object key");
        }
        values.insert_or_assign(std::move(key), std::move(value));
    }

    JsonValue object(std::size_t depth) {
        if (depth >= options_.maxDepth) fail("Maximum JSON nesting depth exceeded");
        ++pos_;
        skipSpace();
        JsonValue::Object values;
        if (take('}')) return values;
        do {
            skipSpace();
            if (peek() != '"') fail("Expected an object key");
            auto key = string();
            skipSpace();
            if (!take(':')) fail("Expected ':' after object key");
            insertObjectValue(values, std::move(key), parseValue(depth + 1));
            skipSpace();
            if (take('}')) return values;
        } while (take(','));
        fail("Expected ',' or '}' in object");
    }

    unsigned hexQuad() {
        unsigned cp = 0;
        for (int i = 0; i < 4; ++i) {
            int nibble = hexDigit(peek());
            if (nibble < 0) fail("Expected four hexadecimal digits in Unicode escape");
            cp = (cp << 4) | static_cast<unsigned>(nibble);
            ++pos_;
        }
        return cp;
    }

    unsigned codePoint() {
        const auto high = hexQuad();
        if (!surrogate(high)) return high;
        if (high >= 0xDC00) fail("Unexpected low surrogate");
        if (!take('\\') || !take('u')) fail("Expected a low surrogate escape");
        const auto low = hexQuad();
        if (low < 0xDC00 || low > 0xDFFF) fail("Invalid low surrogate");
        return 0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00);
    }

    void escape(std::string& value) {
        if (take('u')) {
            appendUtf8(value, codePoint());
            return;
        }
        constexpr std::string_view codes = "\"\\/bfnrt";
        constexpr std::string_view chars = "\"\\/\b\f\n\r\t";
        const auto index = codes.find(peek());
        if (index == std::string_view::npos) fail("Invalid JSON escape");
        value += chars[index];
        ++pos_;
    }

    std::string string() {
        ++pos_;
        std::string value;
        while (pos_ < text_.size()) {
            if (take('"')) return value;
            if (take('\\')) {
                escape(value);
                continue;
            }
            if (static_cast<unsigned char>(peek()) < 0x20) fail("Unescaped control character");
            const auto size = utf8Size(text_.substr(pos_));
            if (size == 0) fail("Invalid UTF-8 in string");
            value += text_.substr(pos_, size);
            pos_ += size;
        }
        fail("Unterminated string");
    }

    void digits() {
        if (!digit(peek())) fail("Expected a digit");
        while (digit(peek())) ++pos_;
    }

    bool exponent() {
        if (!take('e') && !take('E')) return false;
        if (!take('+')) take('-');
        digits();
        return true;
    }

    JsonValue readNumber(std::string_view token, bool real) {
        const char* end = token.data() + token.size();
        if (!real) {
            std::int64_t integer = 0;
            if (std::from_chars(token.data(), end, integer).ec == std::errc{}) return integer;
        }
        double value = 0;
        if (detail::fromCharsFloat(token.data(), end, value).ec != std::errc{})
            fail("JSON number is out of range");
        return value;
    }

    JsonValue number() {
        const auto start = pos_;
        take('-');
        if (!take('0')) digits();
        const bool fraction = take('.');
        if (fraction) digits();
        const bool scientific = exponent();
        return readNumber(text_.substr(start, pos_ - start), fraction || scientific);
    }

    std::string_view text_;
    JsonParseOptions options_;
    std::size_t pos_ = 0;
};

class Writer {
public:
    Writer(unsigned indent, unsigned depthLimit) : indent_(indent), depthLimit_(depthLimit) {}

    std::string write(const JsonValue& value) {
        append(value, 0);
        return std::move(out_);
    }

private:
    void newline(unsigned depth) {
        if (indent_ == 0) return;
        out_ += '\n';
        out_.append(static_cast<std::size_t>(depth) * indent_, ' ');
    }

    void quote(std::string_view value) {
        out_ += '"';
        for (std::size_t i = 0; i < value.size();) {
            constexpr std::string_view escaped = "\"\\\b\f\n\r\t";
            constexpr std::string_view codes = "\"\\bfnrt";
            constexpr std::string_view hex = "0123456789abcdef";
            const auto byte = static_cast<unsigned char>(value[i]);
            const auto index = escaped.find(value[i]);
            if (index != std::string_view::npos) {
                out_ += '\\';
                out_ += codes[index];
                ++i;
            } else if (byte < 0x20) {
                out_ += "\\u00";
                out_ += hex[byte >> 4];
                out_ += hex[byte & 15];
                ++i;
            } else {
                const auto size = utf8Size(value.substr(i));
                if (size == 0) throw std::invalid_argument("Invalid UTF-8 in JSON string");
                out_ += value.substr(i, size);
                i += size;
            }
        }
        out_ += '"';
    }

    void real(double value) {
        if (!std::isfinite(value)) throw std::invalid_argument("Nonfinite JSON number");
        std::array<char, 64> buffer{};
        const auto result =
            detail::toCharsFloat(buffer.data(), buffer.data() + buffer.size(), value);
        const std::string_view token(buffer.data(), result.ptr);
        out_ += token;
        if (token.find_first_of(".eE") == std::string_view::npos) out_ += ".0";
    }

    template<class Container, class AppendElement>
    void container(const Container& values, unsigned depth, std::string_view brackets,
                   AppendElement appendElement) {
        if (depth >= depthLimit_) throw std::invalid_argument("Excessive JSON nesting");
        out_ += brackets.front();
        bool first = true;
        for (const auto& entry : values) {
            if (!first) out_ += ',';
            first = false;
            newline(depth + 1);
            appendElement(entry);
        }
        if (!first) newline(depth);
        out_ += brackets.back();
    }

    static const JsonValue::Object& objectOrEmpty(const JsonValue& value) {
        static const JsonValue::Object empty;
        const auto* obj = value.getIf<JsonValue::Object>();
        return obj ? *obj : empty;
    }

    void append(const JsonValue& value, unsigned depth) {
        switch (value.type()) {
        case JsonValue::Type::Null: out_ += "null"; break;
        case JsonValue::Type::Bool: out_ += *value.getIf<bool>() ? "true" : "false"; break;
        case JsonValue::Type::Int64: out_ += std::to_string(*value.getIf<std::int64_t>()); break;
        case JsonValue::Type::Double: real(*value.getIf<double>()); break;
        case JsonValue::Type::String: quote(*value.getIf<std::string>()); break;
        case JsonValue::Type::Array:
            container(*value.getIf<JsonValue::Array>(), depth, "[]",
                      [&](const JsonValue& entry) { append(entry, depth + 1); });
            break;
        case JsonValue::Type::Object:
            container(objectOrEmpty(value), depth, "{}",
                      [&](const auto& entry) {
                          quote(entry.first);
                          out_ += indent_ == 0 ? ":" : ": ";
                          append(entry.second, depth + 1);
                      });
            break;
        }
    }

    unsigned indent_;
    unsigned depthLimit_;
    std::string out_;
};

} // namespace

namespace detail {

JsonObjectBox::JsonObjectBox(Object value) : ptr(std::make_unique<Object>(std::move(value))) {}

JsonObjectBox::JsonObjectBox(const JsonObjectBox& other)
    : ptr(std::make_unique<Object>(other.ptr ? *other.ptr : Object{})) {}

JsonObjectBox::JsonObjectBox(JsonObjectBox&& other) noexcept = default;

JsonObjectBox& JsonObjectBox::operator=(const JsonObjectBox& other) {
    if (this != &other) ptr = std::make_unique<Object>(other.ptr ? *other.ptr : Object{});
    return *this;
}

JsonObjectBox& JsonObjectBox::operator=(JsonObjectBox&& other) noexcept = default;

JsonObjectBox::~JsonObjectBox() = default;

bool JsonObjectBox::operator==(const JsonObjectBox& other) const {
    if (!ptr && !other.ptr) return true;
    if (!ptr || !other.ptr) return ptr ? ptr->empty() : other.ptr->empty();
    return *ptr == *other.ptr;
}

} // namespace detail

JsonValue::JsonValue(Object value) : value_(detail::JsonObjectBox(std::move(value))) {}

std::optional<JsonValue> JsonValue::parse(std::string_view text, ParseError* error) {
    JsonParseOptions legacy;
    legacy.maxDepth = JsonValue::maxDepth;
    return parse(text, legacy, error);
}

std::optional<JsonValue> JsonValue::parse(std::string_view text, const JsonParseOptions& options,
                                          ParseError* error) {
    if (error) *error = {};
    try {
        return Parser(text, options).parse();
    } catch (const ParseError& failure) {
        if (error) *error = failure;
        return std::nullopt;
    }
}

std::string JsonValue::serialize(unsigned indent) const {
    return serialize(indent, maxDepth);
}

std::string JsonValue::serialize(unsigned indent, unsigned depthLimit) const {
    return Writer(indent, depthLimit).write(*this);
}

} // namespace nuski::core
