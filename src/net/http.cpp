// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/net/net.h>

#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace nuski::net::detail {
namespace {

using View = std::string_view;
constexpr std::size_t headerCap = 65536;

void require(bool ok) {
    if (!ok) throw std::runtime_error("Invalid HTTP framing");
}

std::string lower(View value) {
    std::string result(value);
    for (char& c : result)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return result;
}

View trimRight(View value) {
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
    return value;
}

View trim(View value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    return trimRight(value);
}

bool tokenCharacter(unsigned char c) {
    constexpr View extra = "!#$%&'*+-.^_`|~";
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') || extra.find(c) != View::npos;
}

bool token(View text) {
    return !text.empty() && std::ranges::all_of(text, tokenCharacter);
}

bool printable(View text, bool spaces) {
    for (unsigned char c : text) {
        if (spaces && c == '\t') continue;
        if (c < (spaces ? 32 : 33) || c == 127) return false;
    }
    return true;
}

bool framingField(View name) {
    return name == "content-length" || name == "transfer-encoding";
}

bool reserved(View name) {
    return framingField(name) || name == "host" || name == "connection" ||
           name == "upgrade" || name == "trailer";
}

std::size_t parseNumber(View text, int base) {
    std::size_t n = 0;
    require(!text.empty());
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, n, base);
    require(result.ec == std::errc{} && result.ptr == end);
    return n;
}

bool needsLength(const Request& req) {
    return !req.body.empty() || req.method == "POST" || req.method == "PUT";
}

void validateRequest(const Request& req, View host) {
    require(!host.empty() && printable(host, false) && host.find_first_of("/?#@") == View::npos);
    require(token(req.method) && req.method != "CONNECT");
    require(req.target.starts_with('/') && printable(req.target, false));
    require(req.target.find('#') == View::npos);
}

void appendHeader(std::string& out, View name, View value) {
    require(token(name) && printable(value, true) && !reserved(lower(name)));
    require(name.size() <= headerCap && value.size() <= headerCap);
    out += name;
    out += ": ";
    out += value;
    out += "\r\n";
    require(out.size() <= headerCap);
}

int statusCode(View line, bool& http10) {
    http10 = line.starts_with("HTTP/1.0 ");
    require(http10 || line.starts_with("HTTP/1.1 "));
    require(line.size() >= 12 && (line.size() == 12 || line[12] == ' '));
    auto status = parseNumber(line.substr(9, 3), 10);
    require(status >= 100 && status <= 599);
    require(!http10 || status != 101);
    return static_cast<int>(status);
}

} // namespace

std::string requestBytes(const Request& req, View host, View key, std::size_t limit) {
    validateRequest(req, host);
    require(req.method.size() <= headerCap && req.target.size() <= headerCap && host.size() <= headerCap);
    std::string out = req.method + " " + req.target + " HTTP/1.1\r\nHost: ";
    out += host;
    out += "\r\n";
    for (const auto& [name, value] : req.headers) appendHeader(out, name, value);
    if (!key.empty()) {
        out += "Connection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: ";
        out += key;
        out += "\r\n";
    } else if (needsLength(req)) {
        out += "Content-Length: " + std::to_string(req.body.size()) + "\r\n";
    }
    out += "\r\n";
    require(out.size() <= std::min(headerCap, limit) && req.body.size() <= limit - out.size());
    out += req.body;
    return out;
}

bool hasToken(const Headers& headers, View name, View expected) {
    for (const auto& [field, value] : headers) {
        if (field != name) continue;
        View rest(value);
        while (!rest.empty()) {
            auto comma = rest.find(',');
            if (lower(trim(rest.substr(0, comma))) == expected) return true;
            if (comma == View::npos) break;
            rest.remove_prefix(comma + 1);
        }
    }
    return false;
}

void HttpDecoder::field(View line) {
    if (line.empty()) {
        if (phase_ == Phase::Trailers) phase_ = Phase::Done;
        else framing();
        return;
    }
    auto colon = line.find(':');
    require(colon != View::npos && token(line.substr(0, colon)));
    auto name = lower(line.substr(0, colon));
    std::string value(trim(line.substr(colon + 1)));
    if (phase_ == Phase::Trailers) {
        require(!reserved(name));
        response.trailers.emplace_back(std::move(name), std::move(value));
    } else {
        response.headers.emplace_back(std::move(name), std::move(value));
    }
}

static void validateNoBodyFraming(int status, std::optional<std::size_t> length, bool chunked) {
    if (status < 200) require(!length && !chunked);
    if (status == 204) require(!chunked && (!length || *length == 0));
}

static std::optional<std::size_t> bodyLength(const Response& response, bool& chunked) {
    std::optional<std::size_t> length;
    for (const auto& [name, value] : response.headers) {
        if (!framingField(name)) continue;
        require(!length && !chunked);
        if (name == "content-length") length = parseNumber(value, 10);
        else {
            require(lower(value) == "chunked");
            chunked = true;
        }
    }
    validateNoBodyFraming(response.status, length, chunked);
    return length;
}

void HttpDecoder::framing() {
    bool chunked = false;
    auto length = bodyLength(response, chunked);
    response.keepAlive = !hasToken(response.headers, "connection", "close") &&
                         (!http10_ || hasToken(response.headers, "connection", "keep-alive"));
    if (response.status < 200 && response.status != 101) {
        response = {};
        phase_ = Phase::Status;
        return;
    }
    selectBody(length, chunked);
}

static bool bodylessStatus(int status) {
    return status == 101 || status == 204 || status == 304;
}

void HttpDecoder::selectBody(std::optional<std::size_t> length, bool chunked) {
    require((response.status == 101) == upgrade_);
    if (head_ || bodylessStatus(response.status)) {
        phase_ = Phase::Done;
    } else if (chunked) {
        phase_ = Phase::ChunkSize;
    } else if (length) {
        require(*length <= limit_);
        remaining_ = *length;
        phase_ = remaining_ ? Phase::Fixed : Phase::Done;
    } else {
        response.keepAlive = false;
        phase_ = Phase::UntilClose;
    }
}

void HttpDecoder::chunkSize(View line) {
    auto semicolon = line.find(';');
    if (semicolon != View::npos) {
        require(semicolon + 1 < line.size());
        line = trimRight(line.substr(0, semicolon));
    }
    remaining_ = parseNumber(line, 16);
    require(remaining_ <= limit_ - response.body.size());
    phase_ = remaining_ ? Phase::Chunk : Phase::Trailers;
}

void HttpDecoder::line(View value) {
    require(printable(value, true));
    switch (phase_) {
    case Phase::Status:
        response.status = statusCode(value, http10_);
        phase_ = Phase::Headers;
        break;
    case Phase::Headers:
    case Phase::Trailers: field(value); break;
    case Phase::ChunkSize: chunkSize(value); break;
    case Phase::CrLf:
        require(value.empty());
        phase_ = Phase::ChunkSize;
        break;
    default: require(false);
    }
}

bool HttpDecoder::body() {
    if (pending.empty()) return false;
    if (phase_ == Phase::UntilClose) {
        require(pending.size() <= limit_ - response.body.size());
        response.body.append(pending);
        pending.clear();
        return false;
    }
    auto n = std::min(remaining_, pending.size());
    response.body.append(pending, 0, n);
    pending.erase(0, n);
    remaining_ -= n;
    if (!remaining_) phase_ = phase_ == Phase::Chunk ? Phase::CrLf : Phase::Done;
    return true;
}

bool HttpDecoder::step() {
    if (phase_ == Phase::Fixed || phase_ == Phase::Chunk || phase_ == Phase::UntilClose)
        return body();
    auto end = pending.find("\r\n", scanned_);
    if (end == View::npos) {
        require(pending.size() <= headerCap - metadata_);
        scanned_ = pending.empty() ? 0 : pending.size() - 1;
        return false;
    }
    scanned_ = 0;
    require(end + 2 <= headerCap - metadata_);
    metadata_ += end + 2;
    line(View(pending).substr(0, end));
    pending.erase(0, end + 2);
    return true;
}

bool HttpDecoder::feed(View bytes, bool eof) {
    pending.append(bytes);
    while (phase_ != Phase::Done && step()) {}
    if (eof) {
        if (phase_ == Phase::UntilClose) phase_ = Phase::Done;
        require(phase_ == Phase::Done);
    }
    if (phase_ == Phase::Done && !upgrade_) require(pending.empty());
    return phase_ == Phase::Done;
}

} // namespace nuski::net::detail
