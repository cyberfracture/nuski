// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/url.h"

#include <algorithm>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

namespace nuski::core {
namespace {

constexpr std::string_view subDelims = "!$&'()*+,;=";
constexpr std::string_view pathChars = "!$&'()*+,;=:@/";
constexpr std::string_view queryChars = "!$&'()*+,;=:@/?";
constexpr std::string_view hex = "0123456789ABCDEF";

bool digit(char c) { return c >= '0' && c <= '9'; }
bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool equalIgnoreCase(std::string_view left, std::string_view right) {
    return std::ranges::equal(left, right, {}, lower, lower);
}

bool unreserved(char c) {
    return alpha(c) || digit(c) || std::string_view("-._~").find(c) != std::string_view::npos;
}

int nibble(char c) {
    const auto index = hex.find(c >= 'a' && c <= 'f' ? static_cast<char>(c - 'a' + 'A') : c);
    return index == std::string_view::npos ? -1 : static_cast<int>(index);
}

int escapedByte(std::string_view text, std::size_t at) {
    if (text.size() - at < 3) return -1;
    const int high = nibble(text[at + 1]);
    const int low = nibble(text[at + 2]);
    return high < 0 || low < 0 ? -1 : high * 16 + low;
}

bool validComponent(std::string_view text, std::string_view extra) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (unreserved(c) || extra.find(c) != std::string_view::npos) continue;
        if (c != '%' || escapedByte(text, i) < 0) return false;
        i += 2;
    }
    return true;
}

bool validScheme(std::string_view text) {
    if (text.empty() || !alpha(text.front())) return false;
    return std::ranges::all_of(text.substr(1), [](char c) {
        return alpha(c) || digit(c) || std::string_view("+-.").find(c) != std::string_view::npos;
    });
}

bool futureAddressTail(std::string_view tail) {
    return std::ranges::all_of(tail, [](char c) {
        return unreserved(c) || subDelims.find(c) != std::string_view::npos || c == ':';
    });
}

bool validFutureAddress(std::string_view ip) {
    const auto dot = ip.find('.');
    if (dot == std::string_view::npos || dot < 2 || dot + 1 == ip.size()) return false;
    const auto version = ip.substr(1, dot - 1);
    return std::ranges::all_of(version, [](char c) { return nibble(c) >= 0; })
        && futureAddressTail(ip.substr(dot + 1));
}

bool validIpLiteral(std::string_view ip) {
    if (ip.empty() || ip.find('\0') != std::string_view::npos) return false;
    if (lower(ip.front()) == 'v') return validFutureAddress(ip);
    in6_addr address{};
    const std::string text(ip);
#ifdef _WIN32
    return InetPtonA(AF_INET6, text.c_str(), &address) == 1;
#else
    return inet_pton(AF_INET6, text.c_str(), &address) == 1;
#endif
}

bool parseHost(Url& url, std::string_view text) {
    auto end = text.find(':');
    if (text.starts_with('[')) {
        const auto bracket = text.find(']');
        if (bracket == std::string_view::npos || !validIpLiteral(text.substr(1, bracket - 1)))
            return false;
        end = bracket + 1;
    } else if (!validComponent(text.substr(0, end), subDelims)) {
        return false;
    }
    url.host = text.substr(0, end);
    if (end == std::string_view::npos || end == text.size()) return true;
    const auto port = text.substr(end + 1);
    if (text[end] != ':' || !std::ranges::all_of(port, digit)) return false;
    url.port = port;
    return true;
}

bool parseAuthority(Url& url, std::string_view text) {
    url.hasAuthority = true;
    const auto at = text.find('@');
    if (at != std::string_view::npos) {
        const auto userinfo = text.substr(0, at);
        if (!validComponent(userinfo, "!$&'()*+,;=:")) return false;
        url.userinfo = userinfo;
        text.remove_prefix(at + 1);
    }
    return parseHost(url, text);
}

bool parsePath(Url& url, std::string_view text) {
    const auto colon = text.find(':');
    if (colon < text.find('/')) {
        const auto scheme = text.substr(0, colon);
        if (!validScheme(scheme)) return false;
        url.scheme = scheme;
        text.remove_prefix(colon + 1);
    }
    if (text.starts_with("//")) {
        text.remove_prefix(2);
        const auto slash = std::min(text.find('/'), text.size());
        if (!parseAuthority(url, text.substr(0, slash))) return false;
        text.remove_prefix(slash);
    }
    url.path = text;
    return validComponent(text, pathChars);
}

bool splitSuffix(std::string_view& text, char separator, std::optional<std::string>& part) {
    const auto at = text.find(separator);
    if (at == std::string_view::npos) return true;
    const auto suffix = text.substr(at + 1);
    if (!validComponent(suffix, queryChars)) return false;
    part = suffix;
    text = text.substr(0, at);
    return true;
}

void popSegment(std::string& path) {
    const auto slash = path.rfind('/');
    path.resize(slash == std::string::npos ? 0 : slash);
}

bool removeDotPrefix(std::string_view& path, std::string& output) {
    if (path.starts_with("../") || path.starts_with("./")) {
        path.remove_prefix(path[1] == '.' ? 3 : 2);
        return true;
    }
    if (path == "/." || path.starts_with("/./")) {
        path = path == "/." ? "/" : path.substr(2);
        return true;
    }
    if (path == "/.." || path.starts_with("/../")) {
        path = path == "/.." ? "/" : path.substr(3);
        popSegment(output);
        return true;
    }
    return false;
}

std::string removeDots(std::string_view path) {
    std::string output;
    while (!path.empty()) {
        if (removeDotPrefix(path, output)) continue;
        if (path == "." || path == "..") break;
        const auto end = std::min(path.find('/', path.starts_with('/') ? 1 : 0), path.size());
        output += path.substr(0, end);
        path.remove_prefix(end);
    }
    return output;
}

std::string mergePath(const Url& base, const std::string& path) {
    if (path.starts_with('/')) return path;
    if (base.hasAuthority && base.path.empty()) return '/' + path;
    const auto slash = base.path.rfind('/');
    return (slash == std::string::npos ? std::string{} : base.path.substr(0, slash + 1)) + path;
}

std::optional<Url::QueryParam> parseParam(std::string_view field) {
    const auto equals = field.find('=');
    auto key = Url::percentDecode(field.substr(0, equals));
    if (!key) return std::nullopt;
    if (equals == std::string_view::npos) return Url::QueryParam{std::move(*key), std::nullopt};
    auto value = Url::percentDecode(field.substr(equals + 1));
    if (!value) return std::nullopt;
    return Url::QueryParam{std::move(*key), std::move(value)};
}

bool plainFileUrl(const Url& url) {
    return equalIgnoreCase(url.scheme, "file") && !url.userinfo && !url.port
        && !url.query && !url.fragment;
}

bool localHost(std::string_view host) {
    return host.empty() || equalIgnoreCase(host, "localhost");
}

#ifdef _WIN32
std::optional<std::filesystem::path> windowsPath(std::string_view host, std::string path) {
    if (!localHost(host)) {
        auto server = Url::percentDecode(host);
        if (!server || server->find_first_of("/\\:\0", 0, 4) != std::string::npos)
            return std::nullopt;
        path = "//" + *server + path;
    } else {
        if (path.size() < 4 || !alpha(path[1]) || path.substr(2, 2) != ":/")
            return std::nullopt;
        path.erase(0, 1);
    }
    return std::filesystem::path(std::u8string(path.begin(), path.end()));
}
#endif

} // namespace

std::optional<Url> Url::parse(std::string_view text) {
    Url url;
    if (!splitSuffix(text, '#', url.fragment)) return std::nullopt;
    if (!splitSuffix(text, '?', url.query)) return std::nullopt;
    if (!parsePath(url, text)) return std::nullopt;
    return url;
}

std::string Url::toString() const {
    std::string text;
    if (!scheme.empty()) text = scheme + ':';
    if (hasAuthority) {
        text += "//";
        if (userinfo) text += *userinfo + '@';
        text += host;
        if (port) text += ':' + *port;
    }
    text += path;
    if (query) text += '?' + *query;
    if (fragment) text += '#' + *fragment;
    return text;
}

Url Url::resolve(const Url& reference) const {
    if (!reference.scheme.empty() || reference.hasAuthority) {
        auto target = reference;
        if (target.scheme.empty()) target.scheme = scheme;
        target.path = removeDots(target.path);
        return target;
    }
    auto target = *this;
    target.fragment = reference.fragment;
    if (reference.path.empty()) {
        if (reference.query) target.query = reference.query;
    } else {
        target.path = removeDots(mergePath(*this, reference.path));
        target.query = reference.query;
    }
    return target;
}

std::string Url::percentEncode(std::string_view bytes, std::string_view extraSafe) {
    std::string encoded;
    for (const unsigned char byte : bytes) {
        const auto c = static_cast<char>(byte);
        if (unreserved(c) || extraSafe.find(c) != std::string_view::npos) {
            encoded += c;
        } else {
            encoded += '%';
            encoded += hex[byte >> 4];
            encoded += hex[byte & 15];
        }
    }
    return encoded;
}

std::optional<std::string> Url::percentDecode(std::string_view bytes) {
    std::string decoded;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] != '%') {
            decoded += bytes[i];
            continue;
        }
        const int byte = escapedByte(bytes, i);
        if (byte < 0) return std::nullopt;
        decoded += static_cast<char>(byte);
        i += 2;
    }
    return decoded;
}

std::vector<Url::QueryParam> Url::queryParams() const {
    if (!query || query->empty()) return {};
    auto remaining = std::string_view(*query);
    std::vector<QueryParam> params;
    for (;;) {
        const auto amp = remaining.find('&');
        if (auto param = parseParam(remaining.substr(0, amp))) params.push_back(std::move(*param));
        if (amp == std::string_view::npos) return params;
        remaining.remove_prefix(amp + 1);
    }
}

void Url::setQueryParams(const std::vector<QueryParam>& params) {
    if (params.empty()) {
        query.reset();
        return;
    }
    auto& text = query.emplace();
    bool first = true;
    for (const auto& param : params) {
        if (!first) text += '&';
        first = false;
        text += percentEncode(param.key);
        if (param.value) text += '=' + percentEncode(*param.value);
    }
}

void Url::removeQueryParam(std::string_view key) {
    auto params = queryParams();
    if (std::erase_if(params, [&](const QueryParam& param) { return param.key == key; }))
        setQueryParams(params);
}

std::optional<Url> Url::fromLocalPath(const std::filesystem::path& local) {
    if (!local.is_absolute()) return std::nullopt;
    const auto utf8 = local.generic_u8string();
    const std::string path(utf8.begin(), utf8.end());
    if (path.find('\0') != std::string::npos) return std::nullopt;
#ifdef _WIN32
    if (path.starts_with("//")) {
        const auto slash = path.find('/', 2);
        if (slash == std::string::npos) return std::nullopt;
        return parse("file://" + percentEncode(std::string_view(path).substr(2, slash - 2))
                     + percentEncode(std::string_view(path).substr(slash), "/:"));
    }
    return parse("file:///" + percentEncode(path, "/:"));
#else
    return parse("file://" + percentEncode(path, "/"));
#endif
}

std::optional<std::filesystem::path> Url::toLocalPath() const {
    if (!plainFileUrl(*this)) return std::nullopt;
    auto decoded = percentDecode(path);
    if (!decoded || !decoded->starts_with('/') || decoded->find('\0') != std::string::npos)
        return std::nullopt;
#ifdef _WIN32
    return windowsPath(host, std::move(*decoded));
#else
    return localHost(host) ? std::optional(std::filesystem::path(*decoded)) : std::nullopt;
#endif
}

} // namespace nuski::core
