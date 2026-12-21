// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nuski::core {

struct ParseError {
    std::string message;
    std::size_t line = 1;
    std::size_t column = 1;
};

struct JsonParseOptions {
    bool rejectDuplicateKeys = false;
    std::size_t maxDepth = 64;
};

class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;
    enum class Type { Null, Bool, Int64, Double, String, Array, Object };
    static constexpr unsigned maxDepth = 128;

    JsonValue() = default;
    JsonValue(std::nullptr_t) {}
    JsonValue(bool value) : value_(value) {}
    template<std::signed_integral T>
    JsonValue(T value) : value_(static_cast<std::int64_t>(value)) {}
    JsonValue(double value) : value_(value) {}
    JsonValue(const char* value) : value_(std::string(value)) {}
    JsonValue(std::string_view value) : value_(std::string(value)) {}
    JsonValue(std::string value) : value_(std::move(value)) {}
    JsonValue(Array value) : value_(std::move(value)) {}
    JsonValue(Object value) : value_(std::move(value)) {}

    Type type() const noexcept { return static_cast<Type>(value_.index()); }
    template<class T> const T* getIf() const noexcept { return std::get_if<T>(&value_); }
    template<class T> T* getIf() noexcept { return std::get_if<T>(&value_); }
    bool operator==(const JsonValue&) const = default;

    static std::optional<JsonValue> parse(std::string_view text, ParseError* error = nullptr);
    static std::optional<JsonValue> parse(std::string_view text, const JsonParseOptions& options,
                                          ParseError* error = nullptr);
    // A positive indent specifies spaces per nesting level. Invalid UTF-8,
    // nonfinite doubles and excessive nesting throw std::invalid_argument.
    std::string serialize(unsigned indent = 0) const;

private:
    std::variant<std::monostate, bool, std::int64_t, double, std::string, Array, Object> value_;
};

} // namespace nuski::core
