// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/i18n/i18n.h>
#include "../core/float_chars.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <utility>

namespace nuski::i18n {
namespace {

char asciiUpper(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

bool isAlpha(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

bool allAlpha(std::string_view s) noexcept {
    for (char ch : s) {
        if (!isAlpha(ch)) return false;
    }
    return !s.empty();
}

std::string formatSubtag(std::string_view part, size_t index) {
    std::string out(part);
    for (char& ch : out) ch = detail::asciiLower(ch);
    if (index == 0) return out;
    if (out.size() == 4 && allAlpha(out)) {
        out[0] = asciiUpper(out[0]);
    } else if (out.size() == 2 && allAlpha(out)) {
        for (char& ch : out) ch = asciiUpper(ch);
    }
    return out;
}

void pushUnique(std::vector<std::string>& chain, std::string value) {
    if (value.empty()) return;
    if (std::find(chain.begin(), chain.end(), value) == chain.end()) {
        chain.push_back(std::move(value));
    }
}

void appendTagChain(std::vector<std::string>& chain, std::string norm) {
    while (!norm.empty()) {
        pushUnique(chain, norm);
        const size_t dash = norm.rfind('-');
        if (dash == std::string::npos) break;
        norm.resize(dash);
    }
}

std::string formatDoubleCompact(double val) {
    if (!std::isfinite(val)) return "0";
    if (val == 0.0) return "0";
    std::array<char, 384> buf{};
    auto [ptr, ec] = core::detail::toCharsFloat(buf.data(), buf.data() + buf.size(), val,
                                                std::chars_format::fixed);
    if (ec != std::errc{}) return "0";
    return std::string(buf.data(), ptr);
}

const FormatArg* findArg(std::span<const FormatArg> args, std::string_view name) noexcept {
    for (const auto& arg : args) {
        if (arg.name == name) return &arg;
    }
    return nullptr;
}

std::optional<DecimalOperand> inferPluralCount(std::span<const FormatArg> args) {
    if (const auto* byCount = findArg(args, "count")) {
        if (auto dec = byCount->toDecimal()) return dec;
    }
    if (const auto* byN = findArg(args, "n")) {
        if (auto dec = byN->toDecimal()) return dec;
    }
    for (const auto& arg : args) {
        if (auto dec = arg.toDecimal()) return dec;
    }
    return std::nullopt;
}

void setError(core::ParseError* err, std::string msg) {
    if (err) err->message = std::move(msg);
}

size_t formatBraceToken(std::string_view tmpl, size_t pos, std::span<const FormatArg> args,
                        std::string& out) {
    if (pos + 1 < tmpl.size() && tmpl[pos + 1] == '{') {
        out.push_back('{');
        return pos + 2;
    }
    const size_t close = tmpl.find('}', pos + 1);
    if (close == std::string_view::npos) {
        out.push_back('{');
        return pos + 1;
    }
    const auto name = tmpl.substr(pos + 1, close - pos - 1);
    if (const auto* arg = findArg(args, name)) {
        out.append(arg->toString());
    } else {
        out.append(tmpl.substr(pos, close - pos + 1));
    }
    return close + 1;
}

bool parsePluralObject(const core::JsonValue::Object& obj,
                       std::array<std::optional<std::string>, 6>& forms, bool& isOrdinal,
                       core::ParseError* error) {
    bool hasAnyForm = false;
    for (const auto& [k, v] : obj) {
        const auto* str = v.getIf<std::string>();
        if (!str) {
            setError(error, "Plural catalog entry values must be strings");
            return false;
        }
        if (k == "type") {
            isOrdinal = (*str == "ordinal");
            continue;
        }
        if (auto cat = parsePluralCategory(k)) {
            forms[static_cast<size_t>(*cat)] = *str;
            hasAnyForm = true;
        }
    }
    if (!hasAnyForm) setError(error, "Plural catalog entry has no plural category keys");
    return hasAnyForm;
}

} // namespace

std::optional<PluralCategory> parsePluralCategory(std::string_view name) noexcept {
    constexpr std::array<std::pair<std::string_view, PluralCategory>, 6> kMap{{
        {"zero", PluralCategory::Zero},
        {"one", PluralCategory::One},
        {"two", PluralCategory::Two},
        {"few", PluralCategory::Few},
        {"many", PluralCategory::Many},
        {"other", PluralCategory::Other},
    }};
    for (const auto& [label, cat] : kMap) {
        if (detail::eqAsciiLower(name, label)) return cat;
    }
    return std::nullopt;
}

DecimalOperand DecimalOperand::fromDouble(double value, int fractionalDigits) {
    if (!std::isfinite(value)) return {};
    const double mag = std::fabs(value);
    std::array<char, 384> buf{};
    std::to_chars_result res{};
    if (fractionalDigits >= 0) {
        const int prec = std::clamp(fractionalDigits, 0, 12);
        res = core::detail::toCharsFloat(buf.data(), buf.data() + buf.size(), mag,
                                         std::chars_format::fixed, prec);
    } else {
        res = core::detail::toCharsFloat(buf.data(), buf.data() + buf.size(), mag,
                                         std::chars_format::fixed);
    }
    if (res.ec != std::errc{}) return {};
    return DecimalOperand::parse(
        std::string_view(buf.data(), static_cast<size_t>(res.ptr - buf.data())));
}

std::string DecimalOperand::toString() const {
    std::string out = std::to_string(i);
    if (v == 0) return out;
    out.push_back('.');
    const std::string frac = std::to_string(f);
    if (frac.size() < v) out.append(v - frac.size(), '0');
    out.append(frac);
    return out;
}

std::string normalizeLocale(std::string_view locale) {
    std::string out;
    size_t pos = 0;
    size_t index = 0;
    while (pos < locale.size()) {
        size_t end = pos;
        while (end < locale.size() && locale[end] != '-' && locale[end] != '_') ++end;
        if (end > pos) {
            if (!out.empty()) out.push_back('-');
            out.append(formatSubtag(locale.substr(pos, end - pos), index++));
        }
        pos = end < locale.size() ? end + 1 : end;
    }
    return out;
}

std::vector<std::string> localeFallbackChain(std::string_view locale, std::string_view fallback) {
    std::vector<std::string> chain;
    appendTagChain(chain, normalizeLocale(locale));
    appendTagChain(chain, normalizeLocale(fallback));
    return chain;
}

std::string FormatArg::toString() const {
    if (const auto* s = std::get_if<std::string>(&value)) return *s;
    if (const auto* n = std::get_if<int64_t>(&value)) return std::to_string(*n);
    if (const auto* d = std::get_if<double>(&value)) return formatDoubleCompact(*d);
    if (const auto* op = std::get_if<DecimalOperand>(&value)) return op->toString();
    return {};
}

std::optional<DecimalOperand> FormatArg::toDecimal() const {
    if (const auto* n = std::get_if<int64_t>(&value)) return DecimalOperand::fromInt(*n);
    if (const auto* d = std::get_if<double>(&value)) return DecimalOperand::fromDouble(*d);
    if (const auto* op = std::get_if<DecimalOperand>(&value)) return *op;
    return std::nullopt;
}

std::string formatTemplate(std::string_view tmpl, std::span<const FormatArg> args) {
    std::string out;
    out.reserve(tmpl.size());
    for (size_t pos = 0; pos < tmpl.size();) {
        if (tmpl[pos] == '{') {
            pos = formatBraceToken(tmpl, pos, args, out);
            continue;
        }
        if (tmpl[pos] == '}' && pos + 1 < tmpl.size() && tmpl[pos + 1] == '}') {
            out.push_back('}');
            pos += 2;
            continue;
        }
        out.push_back(tmpl[pos++]);
    }
    return out;
}

std::string formatTemplate(std::string_view tmpl, std::initializer_list<FormatArg> args) {
    return formatTemplate(tmpl, std::span<const FormatArg>(args.begin(), args.size()));
}

void MessageCatalog::setFallbackLocale(std::string locale) {
    fallbackLocale_ = normalizeLocale(locale);
}

void MessageCatalog::clear() noexcept {
    catalogs_.clear();
}

bool MessageCatalog::loadLocaleObject(const std::string& normLocale,
                                      const core::JsonValue::Object& obj,
                                      core::ParseError* error) {
    if (normLocale.empty()) {
        setError(error, "Locale tag must not be empty");
        return false;
    }
    LocaleMessages parsed;
    for (const auto& [key, val] : obj) {
        MessageEntry entry;
        if (const auto* str = val.getIf<std::string>()) {
            entry.simple = *str;
        } else if (const auto* pluralObj = val.getIf<core::JsonValue::Object>()) {
            entry.isPlural = true;
            if (!parsePluralObject(*pluralObj, entry.pluralForms, entry.isOrdinal, error)) {
                return false;
            }
        } else {
            setError(error, "Catalog values must be strings or plural objects");
            return false;
        }
        parsed.insert_or_assign(key, std::move(entry));
    }
    auto& target = catalogs_[normLocale];
    for (auto& [key, entry] : parsed) target.insert_or_assign(key, std::move(entry));
    return true;
}

bool MessageCatalog::loadLocaleJson(std::string_view locale, std::string_view jsonText,
                                    core::ParseError* error) {
    auto root = core::JsonValue::parse(jsonText, error);
    if (!root) return false;
    const auto* obj = root->getIf<core::JsonValue::Object>();
    if (!obj) {
        setError(error, "Locale JSON catalog root must be an object");
        return false;
    }
    return loadLocaleObject(normalizeLocale(locale), *obj, error);
}

bool MessageCatalog::loadMultiLocaleJson(std::string_view jsonText, core::ParseError* error) {
    auto root = core::JsonValue::parse(jsonText, error);
    if (!root) return false;
    const auto* obj = root->getIf<core::JsonValue::Object>();
    if (!obj) {
        setError(error, "Multi-locale JSON catalog root must be an object");
        return false;
    }
    for (const auto& [locale, child] : *obj) {
        const auto* childObj = child.getIf<core::JsonValue::Object>();
        if (!childObj) {
            setError(error, "Each locale entry in multi-locale JSON must be an object");
            return false;
        }
        if (!loadLocaleObject(normalizeLocale(locale), *childObj, error)) return false;
    }
    return true;
}

std::optional<MessageCatalog::ResolvedEntry> MessageCatalog::resolve(std::string_view locale,
                                                                     std::string_view key) const {
    for (const auto& tag : localeFallbackChain(locale, fallbackLocale_)) {
        const auto catIt = catalogs_.find(tag);
        if (catIt == catalogs_.end()) continue;
        const auto msgIt = catIt->second.find(key);
        if (msgIt != catIt->second.end()) {
            return ResolvedEntry{catIt->first, &msgIt->second};
        }
    }
    return std::nullopt;
}

bool MessageCatalog::hasKey(std::string_view locale, std::string_view key) const {
    return resolve(locale, key).has_value();
}

std::optional<std::string_view> MessageCatalog::lookupRaw(std::string_view locale,
                                                          std::string_view key) const {
    const auto found = resolve(locale, key);
    if (!found || found->entry->isPlural) return std::nullopt;
    return std::string_view(found->entry->simple);
}

std::string_view MessageCatalog::selectPluralTemplate(const ResolvedEntry& resolved,
                                                      DecimalOperand count,
                                                      bool ordinal) const noexcept {
    const auto& entry = *resolved.entry;
    if (!entry.isPlural) return entry.simple;
    const PluralCategory cat = ordinal ? pluralOrdinal(resolved.locale, count)
                                       : pluralCardinal(resolved.locale, count);
    if (const auto& exact = entry.pluralForms[static_cast<size_t>(cat)]) return *exact;
    if (const auto& other = entry.pluralForms[static_cast<size_t>(PluralCategory::Other)]) {
        return *other;
    }
    for (const auto& form : entry.pluralForms) {
        if (form) return *form;
    }
    return {};
}

std::string MessageCatalog::format(std::string_view locale, std::string_view key,
                                   std::span<const FormatArg> args) const {
    const auto found = resolve(locale, key);
    if (!found) return std::string(key);
    if (!found->entry->isPlural) return formatTemplate(found->entry->simple, args);
    const auto count = inferPluralCount(args).value_or(DecimalOperand::fromInt(0));
    return formatTemplate(selectPluralTemplate(*found, count, found->entry->isOrdinal), args);
}

std::string MessageCatalog::format(std::string_view locale, std::string_view key,
                                   std::initializer_list<FormatArg> args) const {
    return format(locale, key, std::span<const FormatArg>(args.begin(), args.size()));
}

std::string MessageCatalog::formatPlural(std::string_view locale, std::string_view key,
                                         DecimalOperand count,
                                         std::span<const FormatArg> args) const {
    const auto found = resolve(locale, key);
    if (!found) return std::string(key);
    const auto tmpl = selectPluralTemplate(*found, count, found->entry->isOrdinal);
    if (findArg(args, "count") != nullptr) return formatTemplate(tmpl, args);
    std::vector<FormatArg> merged(args.begin(), args.end());
    merged.emplace_back("count", count);
    return formatTemplate(tmpl, merged);
}

std::string MessageCatalog::formatPlural(std::string_view locale, std::string_view key,
                                         DecimalOperand count,
                                         std::initializer_list<FormatArg> args) const {
    return formatPlural(locale, key, count, std::span<const FormatArg>(args.begin(), args.size()));
}

std::string MessageCatalog::formatPlural(std::string_view locale, std::string_view key,
                                         int64_t count,
                                         std::initializer_list<FormatArg> args) const {
    return formatPlural(locale, key, DecimalOperand::fromInt(count), args);
}

std::string MessageCatalog::formatOrdinal(std::string_view locale, std::string_view key,
                                          DecimalOperand count,
                                          std::span<const FormatArg> args) const {
    const auto found = resolve(locale, key);
    if (!found) return std::string(key);
    const auto tmpl = selectPluralTemplate(*found, count, true);
    if (findArg(args, "n") != nullptr || findArg(args, "count") != nullptr) {
        return formatTemplate(tmpl, args);
    }
    std::vector<FormatArg> merged(args.begin(), args.end());
    merged.emplace_back("n", count);
    merged.emplace_back("count", count);
    return formatTemplate(tmpl, merged);
}

std::string MessageCatalog::formatOrdinal(std::string_view locale, std::string_view key,
                                          int64_t count,
                                          std::initializer_list<FormatArg> args) const {
    return formatOrdinal(locale, key, DecimalOperand::fromInt(count),
                         std::span<const FormatArg>(args.begin(), args.size()));
}

} // namespace nuski::i18n
