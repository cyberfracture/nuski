// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/file_lock.h"
#include "nuski/core/file_watcher.h"
#include "nuski/core/fs.h"
#include "nuski/core/ipc.h"
#include "nuski/core/json.h"
#include "nuski/core/process.h"
#include "nuski/core/regex.h"
#include "nuski/core/url.h"
#include "../src/core/float_chars.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <source_location>
#include <thread>

#ifndef _WIN32
#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace nuski::core;
using namespace std::chrono_literals;
using Path = std::filesystem::path;

namespace {

void check(bool success, const char* expression,
           std::source_location where = std::source_location::current()) {
    if (success) return;
    std::cerr << where.file_name() << ':' << where.line() << ": " << expression << '\n';
    std::abort();
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression)

struct TempDirectory {
    Path path = std::filesystem::temp_directory_path() / ("nuski-" + uuidV4().substr(0, 16));

    TempDirectory() { CHECK(std::filesystem::create_directory(path)); }
    ~TempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

JsonValue json(std::string_view text) {
    ParseError error;
    auto value = JsonValue::parse(text, &error);
    if (!value) std::cerr << error.line << ':' << error.column << ": " << error.message << '\n';
    CHECK(value);
    return std::move(*value);
}

void testJsonValues() {
    auto value = json(R"({"z":null,"a":[true,false,1,1.0,-9223372036854775808,"\uD83D\uDE03"],"m":{}})");
    const auto compact = value.serialize();
    CHECK(compact == R"({"a":[true,false,1,1.0,-9223372036854775808,"😃"],"m":{},"z":null})");
    CHECK(json(compact) == value);
    CHECK(json(value.serialize(2)) == value);
    CHECK(json(R"({"b":2,"a":1,"b":3})").serialize(2) == "{\n  \"a\": 1,\n  \"b\": 3\n}");
    const std::string_view escapedJson = R"("\u00A9\u20AC\u0000\/\n\r\t\b\f\\\"")";
    const std::string_view expectedJson = "\"\xC2\xA9\xE2\x82\xAC\\u0000/\\n\\r\\t\\b\\f\\\\\\\"\"";
    CHECK(json(escapedJson).serialize() == expectedJson);
    CHECK(json("9223372036854775807").getIf<std::int64_t>());
    CHECK(json("9223372036854775808").getIf<double>());
    CHECK(json("-0.0").serialize() == "-0.0");
    CHECK(json("1.25e+3") == JsonValue(1250.0));
}

void testJsonErrors() {
    constexpr std::array malformed{
        "", "True", "nan", "01", "-01", "+1", "1.", "1e-", "1e400", "[] []",
        "[1,]", "{\"a\":1,}", "{a:1}", "{\"a\" 1}", "\"\\x\"", "\"\\u00X0\"",
        "\"\\uD800\"", "\"\\uDC00\"", "\"\\uD800\\u0041\"", "\"\xC0\xAF\"",
        "\"\xED\xA0\x80\"", "\"\xF4\x90\x80\x80\"", "\"\t\"", "\"unfinished"
    };
    ParseError error;
    for (auto text : malformed) {
        CHECK(!JsonValue::parse(text, &error));
        CHECK(!error.message.empty());
    }
    CHECK(!JsonValue::parse("{\n  \"a\": }", &error));
    CHECK(error.line == 2);
    CHECK(error.column == 8);
    CHECK(!JsonValue::parse("[\r\n1,\r]", &error));
    CHECK(error.line == 3);
    CHECK(error.column == 1);
    CHECK(JsonValue::parse(" null \r\n ", &error));
    CHECK(error.message.empty());

    std::string nested(128, '[');
    nested.append(128, ']');
    CHECK(json(nested).serialize() == nested);
    CHECK(!JsonValue::parse('[' + nested + ']', &error));
    CHECK(error.message.find("depth") != std::string::npos);
}

void testJsonWriterErrors() {
    const auto rejects = [](const JsonValue& value) {
        try {
            value.serialize();
            return false;
        } catch (const std::invalid_argument&) {
            return true;
        }
    };
    CHECK(rejects(JsonValue(std::numeric_limits<double>::infinity())));
    CHECK(rejects(JsonValue(std::string("\xFF"))));
    JsonValue nested;
    for (unsigned i = 0; i <= JsonValue::maxDepth; ++i) {
        JsonValue::Array parent;
        parent.push_back(std::move(nested));
        nested = std::move(parent);
    }
    CHECK(rejects(nested));
    const unsigned limit = JsonValue::maxDepth + 1;
    const auto bytes = nested.serialize(0, limit);
    CHECK(JsonValue::parse(bytes, nuski::core::JsonParseOptions{true, limit}) == nested);
    CHECK(JsonValue(42).serialize(2, 0) == "42");
    bool rejected = false;
    try {
        JsonValue(JsonValue::Object{}).serialize(0, 0);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    CHECK(rejected);
}

void checkParseDouble(std::string_view text, double expected, std::size_t consumed) {
    double out = 0.0;
    const auto res = detail::fromCharsFloat(text.data(), text.data() + text.size(), out);
    CHECK(res.ec == std::errc{});
    CHECK(res.ptr == text.data() + consumed);
    CHECK(out == expected);
}

void checkParseFloat(std::string_view text, float expected, std::size_t consumed) {
    float out = 0.0f;
    const auto res = detail::fromCharsFloat(text.data(), text.data() + text.size(), out);
    CHECK(res.ec == std::errc{});
    CHECK(res.ptr == text.data() + consumed);
    CHECK(out == expected);
}

void checkParseDoubleError(std::string_view text, std::errc expected) {
    double out = 42.0;
    const auto res = detail::fromCharsFloat(text.data(), text.data() + text.size(), out);
    CHECK(res.ec == expected);
    CHECK(out == 42.0);
}

void testFloatCharsParse() {
    checkParseDouble("0.1", 0.1, 3);
    checkParseDouble("1.25e+3", 1250.0, 7);
    checkParseDouble("1e+foo", 1.0, 1);
    const std::string longNum = std::string(280, '0') + "1.5";
    checkParseDouble(longNum, 1.5, longNum.size());

    double negZero = 1.0;
    const std::string_view negZeroStr = "-0.0";
    const auto nz = detail::fromCharsFloat(negZeroStr.data(), negZeroStr.data() + 4, negZero);
    CHECK(nz.ec == std::errc{});
    CHECK(negZero == 0.0);
    CHECK(std::signbit(negZero));

    double subnormal = 0.0;
    const std::string_view subStr = "1e-310";
    const auto sr = detail::fromCharsFloat(subStr.data(), subStr.data() + subStr.size(), subnormal);
    CHECK(sr.ec == std::errc{});
    CHECK(subnormal > 0.0);

    checkParseDoubleError("1e400", std::errc::result_out_of_range);
    checkParseDoubleError("1e-400", std::errc::result_out_of_range);
    checkParseDoubleError(" 1.0", std::errc::invalid_argument);
    checkParseDoubleError("+1.0", std::errc::invalid_argument);
    checkParseDoubleError(".", std::errc::invalid_argument);

    checkParseFloat(".5", 0.5f, 2);
    checkParseFloat("1.", 1.0f, 2);
    checkParseFloat("0x10", 0.0f, 1);
    checkParseFloat("10.5px", 10.5f, 4);
}

void testFloatCharsFormat() {
    auto fmt = [](double v) {
        std::array<char, 64> buf{};
        const auto res = detail::toCharsFloat(buf.data(), buf.data() + buf.size(), v);
        CHECK(res.ec == std::errc{});
        return std::string(buf.data(), res.ptr);
    };
    auto fmtFixed = [](double v) {
        std::array<char, 128> buf{};
        const auto res =
            detail::toCharsFloat(buf.data(), buf.data() + buf.size(), v, std::chars_format::fixed);
        CHECK(res.ec == std::errc{});
        return std::string(buf.data(), res.ptr);
    };
    auto fmtPrec = [](double v, std::chars_format f, int prec) {
        std::array<char, 64> buf{};
        const auto res = detail::toCharsFloat(buf.data(), buf.data() + buf.size(), v, f, prec);
        CHECK(res.ec == std::errc{});
        return std::string(buf.data(), res.ptr);
    };
    CHECK(fmt(0.1) == "0.1");
    CHECK(fmt(-0.0) == "-0");
    CHECK(fmt(1.0) == "1");
    for (double target : {1.0 + std::numeric_limits<double>::epsilon(), 1.0 / 3.0, 0.3}) {
        const std::string text = fmt(target);
        double parsed = 0.0;
        const auto res = detail::fromCharsFloat(text.data(), text.data() + text.size(), parsed);
        CHECK(res.ec == std::errc{} && parsed == target);
    }
    CHECK(fmtFixed(1000000.0) == "1000000");
    CHECK(fmtFixed(0.5) == "0.5");
    CHECK(fmtFixed(1e-5) == "0.00001");
    CHECK(fmtFixed(-1.25e-2) == "-0.0125");
    CHECK(fmtFixed(1.25e+6) == "1250000");
    std::array<char, 3> tiny{};
    CHECK(detail::toCharsFloat(tiny.data(), tiny.data() + tiny.size(), 1000000.0,
                               std::chars_format::fixed)
              .ec == std::errc::value_too_large);
    CHECK(fmtPrec(1.5, std::chars_format::fixed, 2) == "1.50");
    CHECK(fmtPrec(1.0, std::chars_format::fixed, 0) == "1");
    CHECK(fmtPrec(1234.0, std::chars_format::general, 4) == "1234");
    CHECK(fmtPrec(0.5, std::chars_format::general, 4) == "0.5");
}

void testJsonObjectArrayCopyAndMove() {
    std::string payload = "[";
    for (int i = 0; i < 100; ++i) {
        if (i > 0) payload += ',';
        payload += R"({"name":"item-)" + std::to_string(i) + R"(","files":["f.json"],"count":1,"fail":false})";
    }
    payload += ']';
    const auto parsed = json(payload);
    const auto* arr = parsed.getIf<JsonValue::Array>();
    CHECK(arr && arr->size() == 100);
    std::vector<JsonValue::Object> copied;
    for (const auto& entry : *arr) {
        const auto* obj = entry.getIf<JsonValue::Object>();
        CHECK(obj && obj->size() == 4);
        copied.push_back(*obj);
    }
    CHECK(copied.size() == 100);
    CHECK(*copied[99].at("name").getIf<std::string>() == "item-99");
    JsonValue original(JsonValue::Object{{"k", "v"}});
    JsonValue moved(std::move(original));
    CHECK(moved.serialize() == R"({"k":"v"})");
    CHECK(original.serialize() == "{}");
    const JsonValue movedCopy(original);
    CHECK(movedCopy == JsonValue(JsonValue::Object{}));
}

Url url(std::string_view text) {
    auto parsed = Url::parse(text);
    CHECK(parsed);
    return std::move(*parsed);
}

void testUrlComponents() {
    constexpr std::string_view text = "https://u:p@[2001:db8::1]:443/a%20b?x=y#end";
    const auto parsed = url(text);
    CHECK(parsed.scheme == "https");
    CHECK(parsed.hasAuthority);
    CHECK(parsed.userinfo == "u:p");
    CHECK(parsed.host == "[2001:db8::1]");
    CHECK(parsed.port == "443");
    CHECK(parsed.path == "/a%20b");
    CHECK(parsed.query == "x=y");
    CHECK(parsed.fragment == "end");
    CHECK(parsed.toString() == text);
    CHECK(url("//[v1.test:foo]:?#").toString() == "//[v1.test:foo]:?#");
    CHECK(url("urn:isbn:1234").path == "isbn:1234");
    CHECK(Url::percentEncode("a +/#é") == "a%20%2B%2F%23%C3%A9");
    CHECK(Url::percentDecode("a%20+%2f") == "a +/");
    CHECK(!Url::percentDecode("q%2"));
    for (auto bad : {"x y", "x%ZZ", "1a:b", "http://a:b", "//[not-ip]", "//[::1]x",
                     "//a@b@c", "//[v.foo]", "//[::1", "#x#y", "/a\\b"})
        CHECK(!Url::parse(bad));
}

void testUrlResolution() {
    const auto base = url("http://a/b/c/d;p?q");
    constexpr std::array cases{
        std::pair{"g:h", "g:h"}, std::pair{"g", "http://a/b/c/g"},
        std::pair{"./g", "http://a/b/c/g"}, std::pair{"g/", "http://a/b/c/g/"},
        std::pair{"/g", "http://a/g"}, std::pair{"//g", "http://g"},
        std::pair{"?y", "http://a/b/c/d;p?y"}, std::pair{"#s", "http://a/b/c/d;p?q#s"},
        std::pair{"", "http://a/b/c/d;p?q"}, std::pair{".", "http://a/b/c/"},
        std::pair{"..", "http://a/b/"}, std::pair{"../..", "http://a/"},
        std::pair{"../../../g", "http://a/g"}, std::pair{"g/./h", "http://a/b/c/g/h"},
        std::pair{"g/../h", "http://a/b/c/h"}, std::pair{"g?y/../x", "http://a/b/c/g?y/../x"},
        std::pair{"g#s/./x", "http://a/b/c/g#s/./x"}, std::pair{"%2e%2e", "http://a/b/c/%2e%2e"}
    };
    for (const auto& [reference, expected] : cases)
        CHECK(base.resolve(url(reference)).toString() == expected);
    CHECK(url("https://example.org").resolve(url("a")).toString() == "https://example.org/a");
    CHECK(url("https://example.org/#old").resolve(url("?#")).toString() == "https://example.org/?#");
}

void testQueryAndFileUrl(const Path& root) {
    auto parsed = url("https://example.org/?x=1&track=%26&flag&x=2&empty=&plus=a+b#keep");
    const std::vector<Url::QueryParam> expected{
        {"x", "1"}, {"track", "&"}, {"flag", std::nullopt}, {"x", "2"}, {"empty", ""}, {"plus", "a+b"}
    };
    CHECK(parsed.queryParams() == expected);
    parsed.removeQueryParam("track");
    parsed.removeQueryParam("x");
    CHECK(parsed.toString() == "https://example.org/?flag&empty=&plus=a%2Bb#keep");
    parsed.setQueryParams({});
    CHECK(parsed.toString() == "https://example.org/#keep");
    parsed.setQueryParams(expected);
    CHECK(parsed.queryParams() == expected);
    parsed.setQueryParams({{"", std::nullopt}});
    CHECK(parsed.toString() == "https://example.org/?#keep");
    parsed.setQueryParams({});
    CHECK(!parsed.query);

    const auto path = root / "A file #100%.txt";
    auto file = Url::fromLocalPath(path);
    CHECK(file);
    CHECK(file->toString().starts_with("file:///"));
    CHECK(file->toString().find("A%20file%20%23100%25.txt") != std::string::npos);
    CHECK(url(file->toString()).toLocalPath() == path);
    CHECK(!Url::fromLocalPath("relative.txt"));
    CHECK(!url("file:///path%00file").toLocalPath());
}

Regex regex(std::string_view pattern, bool insensitive = false) {
    std::string error;
    auto compiled = Regex::compile(pattern, insensitive, &error);
    if (!compiled) std::cerr << error << '\n';
    CHECK(compiled);
    return std::move(*compiled);
}

void testRegexAndGlob() {
    const auto token = regex(R"(^(foo|bar)+\d?[^x-z]\.[\w\s]+$)", true);
    CHECK(token.match("BARfoo2_.word \t"));
    CHECK(!token.match("fooX.word"));
    CHECK(!token.search("leading foo_.word"));
    CHECK(regex("a.*b").search("  a...b  "));
    CHECK(!regex("a.*b").match("  a...b  "));
    CHECK(!regex("a.b").match("a\nb"));
    CHECK(regex("([a-c]*|x?)*").match("abxxc"));
    CHECK(regex("^$").match(""));
    CHECK(regex("$").search("text"));
    CHECK(!regex("^x").search("ax"));
    CHECK(regex(R"(\[[-a-z]\])").match("[-]"));
    CHECK(regex(R"([a-z-])").match("-"));
    CHECK(regex(R"([]])").match("]"));
    CHECK(!regex(R"([^]])").match("]"));
    CHECK(!regex(R"([^A-Z])", true).match("a"));
    CHECK(regex("").search("text"));
    CHECK(regex("(a|)").match(""));
    for (auto bad : {"(", ")", "[", "[]", "[z-a]", "[a-\\d]", "\\", "*", "a++"}) {
        std::string error;
        CHECK(!Regex::compile(bad, false, &error));
        CHECK(!error.empty());
    }
    CHECK(Glob::match("**a?*.TXT", "Alpha.txt", true));
    CHECK(!Glob::match("a?.txt", "alpha.txt", true));
    CHECK(!Glob::match("*.TXT", "alpha.txt"));
    CHECK(Glob::match("*", ""));
    CHECK(!Glob::match("?", ""));
}

void testRegexComplexity() {
    std::string pattern;
    for (int i = 0; i != 25; ++i) pattern += "a?";
    pattern.append(25, 'a');
    const auto compiled = regex(pattern);
    const std::string input(25, 'a');
    const auto start = std::chrono::steady_clock::now();
    CHECK(compiled.match(input));
    CHECK(std::chrono::steady_clock::now() - start < 5ms);
    CHECK(!compiled.match(input.substr(1)));
    CHECK(compiled.search("x" + input + "y"));
}

std::string contents(const Path& path) {
    std::ifstream file(path, std::ios::binary);
    CHECK(file);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

[[maybe_unused]] bool observedFileChange(FileWatcher& watcher) {
    // A write may complete before an asynchronous directory notification arrives.
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    do {
        if (watcher.poll()) return true;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

void testBatchedFileWatch(const Path& root) {
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    const auto target = root / "watched";
    CHECK(AtomicFile::write(target, "before"));
    FileWatcher watcher;
    CHECK(watcher.watch(target));
    // Odd and equal-length neighboring names exercise byte offsets and filtering.
    for (const auto* name : {"odd", "another", "different"})
        CHECK(AtomicFile::write(root / name, "unrelated"));
    CHECK(AtomicFile::write(target, "after"));
    CHECK(AtomicFile::write(root / "end", "unrelated"));
    CHECK(observedFileChange(watcher));
#else
    (void)root;
#endif
}

void testAtomicFile(const Path& root) {
    const auto file = root / "settings";
    std::string error;
    CHECK(AtomicFile::write(file, std::string_view("a\0b", 3), &error));
    CHECK(error.empty());
    CHECK(contents(file) == std::string("a\0b", 3));

    FileWatcher watcher;
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    CHECK(watcher.watch(file, &error));
#if defined(__linux__) || defined(__APPLE__)
    CHECK(watcher.fd() >= 0);
#else
    CHECK(watcher.fd() == -1);
#endif
    CHECK(!watcher.poll());
    CHECK(AtomicFile::write(root / "elsewhere", "ignore"));
#ifdef __APPLE__
    (void)watcher.poll();
#else
    CHECK(!watcher.poll());
#endif
#else
    CHECK(!watcher.watch(file, &error));
    CHECK(watcher.fd() == -1);
#endif
    for (int i = 0; i != 5; ++i) {
        const auto payload = std::to_string(i);
        CHECK(AtomicFile::write(file, payload, &error));
        CHECK(contents(file) == payload);
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
        CHECK(observedFileChange(watcher));
        CHECK(!watcher.poll());
#endif
    }
    CHECK(!AtomicFile::write(root / "missing" / "file", "x", &error));
    CHECK(!error.empty());
    CHECK(!AtomicFile::write(root, "directory", &error));
    CHECK(contents(file) == "4");
    for (const auto& entry : std::filesystem::directory_iterator(root))
        CHECK(!entry.path().filename().string().starts_with(".nuski-"));
    std::filesystem::remove(file);
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    CHECK(observedFileChange(watcher));
    CHECK(AtomicFile::write(file, ""));
    CHECK(observedFileChange(watcher));
#endif
    watcher.close();
    CHECK(watcher.fd() == -1);
}

void testPathsAndHashes(const Path& self) {
    CHECK(sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
          == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    const auto format = regex("^[0-9a-f]+-[0-9a-f]+-4[0-9a-f]+-[89ab][0-9a-f]+-[0-9a-f]+$");
    std::set<std::string> ids;
    for (int i = 0; i < 32; ++i) {
        const auto id = uuidV4();
        CHECK(id.size() == 36);
        CHECK(id[8] == '-' && id[13] == '-' && id[18] == '-' && id[23] == '-');
        CHECK(format.match(id));
        CHECK(ids.insert(id).second);
    }
    CHECK(StandardPaths::homeDir().is_absolute());
    CHECK(StandardPaths::configDir().is_absolute());
    CHECK(StandardPaths::cacheDir().is_absolute());
    CHECK(StandardPaths::runtimeDir().is_absolute());
    CHECK(StandardPaths::findExecutable(self) == self);
    CHECK(!StandardPaths::findExecutable("nuski-nonexistent-" + uuidV4()));
}

void testFileLock(const Path& root) {
    const auto path = root / "advisory.lock";
    FileLock contender(path);
    {
        FileLock owner(path);
        CHECK(owner.tryLock());
        CHECK(owner.tryLock());
        CHECK(owner.isLocked());
        CHECK(!contender.tryLock());
        const auto start = std::chrono::steady_clock::now();
        CHECK(!contender.lock(15));
        CHECK(std::chrono::steady_clock::now() - start >= 10ms);
        CHECK(!contender.isLocked());
    }
    CHECK(contender.lock(100));
    contender.unlock();
    contender.unlock();
    CHECK(!contender.isLocked());
    CHECK(contender.tryLock());

    FileLock waiter(path);
    std::thread release([&contender] {
        std::this_thread::sleep_for(15ms);
        contender.unlock();
    });
    CHECK(waiter.lock(1000));
    release.join();
}

void testIpcJson(const Path& path) {
    LocalServer server;
    std::string error;
    CHECK(server.listen(path, Framing::Newline, &error));
    CHECK(!server.accept(0, &error));
    CHECK(!error.empty());
    LocalServer duplicate;
    error.clear();
    CHECK(!duplicate.listen(path, Framing::Newline, &error));
    CHECK(!error.empty() && !duplicate.isListening() && server.isListening());
    LocalSocket peer;
    CHECK(peer.connect(path, Framing::Newline, 5000));
    auto client = server.accept(5000);
    CHECK(client);
    CHECK(!client->receive(0, &error));
    CHECK(peer.sendJson(json(R"({"args":["%20","a\nb"],"v":1})"), 5000));
    CHECK(peer.sendJson(true, 5000));
    CHECK(client->receive(5000) == R"({"args":["%20","a\nb"],"v":1})");
    CHECK(client->receiveJson(5000) == JsonValue(true));
    CHECK(client->sendJson(nullptr, 5000));
    CHECK(peer.receiveJson(5000) == JsonValue(nullptr));
    CHECK(!peer.send("embedded\nnewline", 5000, &error));
    CHECK(peer.send("invalid JSON", 5000));
    CHECK(!client->receiveJson(5000, &error));
    CHECK(!error.empty());
    CHECK(peer.sendJson(42, 5000));
    CHECK(client->receiveJson(5000) == JsonValue(42));
#ifndef _WIN32
    struct stat info{};
    CHECK(::stat(path.parent_path().c_str(), &info) == 0);
    CHECK((info.st_mode & 0777) == 0700);
    CHECK(::stat(path.c_str(), &info) == 0);
    CHECK((info.st_mode & 0777) == 0600);
#endif
    client->close();
    peer.close();
    server.close();
    CHECK(!server.isListening());
#ifndef _WIN32
    CHECK(!std::filesystem::exists(path));
#endif
    CHECK(server.listen(path));
}

void testIpcConcurrent(const Path& path, Framing framing) {
    LocalServer server;
    CHECK(server.listen(path, framing));
    LocalSocket first;
    CHECK(first.connect(path, framing, 5000));
    auto reader = server.accept(5000);
    CHECK(reader);
    LocalSocket second;
    CHECK(second.connect(path, framing, 5000));
    auto other = server.accept(5000);
    CHECK(other);
    const std::string big(LocalSocket::maxMessageBytes, 'x');
    std::thread sendBig([&] { CHECK(first.send(big, 5000)); });
    std::thread sendSmall([&] {
        CHECK(first.send("small", 5000));
        CHECK(second.send("independent", 5000));
    });
    const auto before = reader->receive(5000);
    const auto after = reader->receive(5000);
    CHECK(before && after);
    CHECK((*before == big && *after == "small") || (*before == "small" && *after == big));
    CHECK(other->receive(5000) == "independent");
    sendBig.join();
    sendSmall.join();
    CHECK(!first.send(big + 'x', 5000));
    CHECK(first.send("", 5000));
    CHECK(reader->receive(5000) == "");
    if (framing == Framing::LengthPrefixed) {
        const std::string data("a\0\nz", 4);
        CHECK(first.send(data, 5000));
        CHECK(reader->receive(5000) == data);
    }
}

#ifndef _WIN32
class RawSocket {
public:
    explicit RawSocket(const Path& path) {
        fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        CHECK(fd_ >= 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        CHECK(path.native().size() < sizeof(address.sun_path));
        std::memcpy(address.sun_path, path.c_str(), path.native().size() + 1);
#ifdef __APPLE__
        address.sun_len = sizeof(address);
#endif
        CHECK(::connect(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0);
    }

    ~RawSocket() { ::close(fd_); }

    void send(std::string_view bytes) const {
        while (!bytes.empty()) {
            const auto size = ::send(fd_, bytes.data(), bytes.size(), 0);
            if (size < 0 && errno == EINTR) continue;
            CHECK(size > 0);
            bytes.remove_prefix(static_cast<std::size_t>(size));
        }
    }

private:
    int fd_ = -1;
};

void testFragmentedLines(const Path& path) {
    LocalServer server;
    CHECK(server.listen(path));
    RawSocket raw(path);
    auto client = server.accept(5000);
    CHECK(client);
    raw.send("{\"v\":");
    CHECK(!client->receive(0));
    raw.send("1}\n{\"v\":2}\npar");
    CHECK(client->receiveJson(5000) == json(R"({"v":1})"));
    CHECK(client->receiveJson(5000) == json(R"({"v":2})"));
    CHECK(!client->receive(0));
    raw.send("tial\n");
    CHECK(client->receive(5000) == "partial");
}

void testFragmentedLength(const Path& path) {
    LocalServer server;
    CHECK(server.listen(path, Framing::LengthPrefixed));
    RawSocket raw(path);
    auto client = server.accept(5000);
    CHECK(client);
    raw.send(std::string_view("\x03\x00", 2));
    CHECK(!client->receive(0));
    raw.send(std::string_view("\x00\x00" "a", 3));
    CHECK(!client->receive(0));
    raw.send("bc");
    CHECK(client->receive(5000) == "abc");
    raw.send(std::string_view("\x01\x00\x40\x00", 4));
    std::string error;
    CHECK(!client->receive(5000, &error));
    CHECK(error.find("4 MiB") != std::string::npos);
}
#endif

constexpr const char* addedVariable = "NUSKI_CORE_DATA_ADDED";
constexpr const char* removedVariable = "NUSKI_CORE_DATA_REMOVED";
const Process::Arguments literalArguments{"", "two words", "\"quoted\"", "a\\\"b",
                                           "trailing \\", "$(ignored); & | * > <"};

std::optional<std::string> processVariable(const char* name) {
#ifdef _WIN32
    // The process test sets only short, fixed values. A missing key returns size zero.
    char value[64]{};
    std::size_t size = 0;
    CHECK(getenv_s(&size, value, sizeof(value), name) == 0);
    if (size != 0) return value;
#else
    if (const auto* value = std::getenv(name)) return value;
#endif
    return std::nullopt;
}

int childProcess(int argc, char** argv) {
    if (argc != static_cast<int>(literalArguments.size()) + 2) return 1;
    for (std::size_t i = 0; i < literalArguments.size(); ++i) {
        if (argv[i + 2] != literalArguments[i]) return 2;
    }
    if (processVariable(addedVariable) != "literal value; $HOME") return 3;
    if (processVariable(removedVariable)) return 4;
    return 37;
}

int execChildProcess(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string_view mode(argv[1]);
    if (mode == "--exec-basic") {
        const std::string input{std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()};
        std::cout << "out:" << input;
        std::cerr << "err";
        return 23;
    }
    if (mode == "--exec-cwd") {
        std::cout << std::filesystem::current_path().string();
        return 0;
    }
    if (mode == "--exec-sleep") {
        std::this_thread::sleep_for(500ms);
        return 0;
    }
    if (mode == "--exec-flood") {
        std::cout << std::string(65536, 'x');
        return 0;
    }
    if (mode == "--exec-env") {
        return processVariable("NUSKI_EXEC_TEST") == "present" ? 17 : 2;
    }
    return 2;
}

void testProcess(const Path& self, const Path& root) {
#ifdef _WIN32
    CHECK(_putenv_s(removedVariable, "present") == 0);
#else
    CHECK(::setenv(removedVariable, "present", 1) == 0);
#endif
    Process::Arguments args{"--process-child"};
    args.insert(args.end(), literalArguments.begin(), literalArguments.end());
    Process::Environment env{{addedVariable, "literal value; $HOME"}, {removedVariable, std::nullopt}};
    std::string error;
    CHECK(Process::run(self, args, env, &error) == 37);
    CHECK(error.empty());
    CHECK(processVariable(removedVariable) == "present");
    env["PATH"] = self.parent_path().string();
    CHECK(Process::run(self.filename(), args, env, &error) == 37);
    CHECK(!Process::run(root / "missing-program", {}, {}, &error));
    CHECK(!error.empty());
    CHECK(!Process::run(self, {std::string("a\0b", 3)}, {}, &error));
    CHECK(!Process::run(self, {}, {{"invalid=key", "value"}}, &error));
}

void testProcessExec(const Path& self, const Path& root) {
    ProcessSpec spec;
    spec.executable = self;
    spec.arguments = {"--exec-basic"};
    spec.stdinData = std::string(70000, 'x');
    std::string error;
    auto output = Process::exec(spec, &error);
    CHECK(output);
    CHECK(error.empty());
    CHECK(output->exitCode == 23);
    CHECK(output->stdoutData == "out:" + spec.stdinData);
    CHECK(output->stderrData == "err");
    CHECK(!output->timedOut);

    spec.arguments = {"--exec-cwd"};
    spec.stdinData.clear();
    spec.workingDirectory = root;
    output = Process::exec(spec, &error);
    CHECK(output);
    CHECK(output->exitCode == 0);
    CHECK(std::filesystem::equivalent(Path(output->stdoutData), root));

    spec = {};
    spec.executable = self;
    spec.arguments = {"--exec-env"};
    spec.environment = {{"NUSKI_EXEC_TEST", "present"}};
    output = Process::exec(spec, &error);
    CHECK(output);
    CHECK(output->exitCode == 17);
}

void testProcessExecBounds(const Path& self) {
    ProcessSpec spec;
    spec.executable = self;
    spec.arguments = {"--exec-flood"};
    spec.maxOutputBytes = 4096;
    auto output = Process::exec(spec);
    CHECK(output);
    CHECK(output->exitCode == 0);
    CHECK(output->stdoutData.size() == 4096);

    spec.arguments = {"--exec-sleep"};
    spec.maxOutputBytes = 16 * 1024 * 1024;
    spec.timeoutMs = 30;
    const auto start = std::chrono::steady_clock::now();
    output = Process::exec(spec);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    CHECK(output);
    CHECK(output->timedOut);
    CHECK(output->exitCode != 0);
    CHECK(elapsed < 450ms);

    spec.timeoutMs = -1;
    spec.executable = self;
    spec.workingDirectory = self.parent_path() / ("missing-dir-" + uuidV4());
    std::string error;
    CHECK(!Process::exec(spec, &error));
    CHECK(!error.empty());

    spec.workingDirectory.clear();
    spec.executable = self.parent_path() / ("missing-" + uuidV4());
    CHECK(!Process::exec(spec, &error));
    CHECK(!error.empty());
}

void testDetachedBurst(const Path& self, const Path& root) {
    std::vector<Path> markers;
    for (int i = 0; i != 16; ++i) {
        markers.push_back(root / ("detached-" + std::to_string(i)));
        CHECK(Process::spawnDetached(self, {"--detached-child", markers.back().string()}));
    }
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    for (;;) {
        const auto ready = static_cast<std::size_t>(std::count_if(markers.begin(), markers.end(),
            [](const Path& marker) { return std::filesystem::exists(marker); }));
        if (ready == markers.size()) break;
        CHECK(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(2ms);
    }
    for (const auto& marker : markers) CHECK(contents(marker) == "ready");
}

void testDetachedProcess(const Path& self, const Path& root) {
    const auto marker = root / "child-exited";
    CHECK(Process::spawnDetached(self, {"--detached-child", marker.string()}));
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!std::filesystem::exists(marker) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);
    CHECK(contents(marker) == "ready");
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]).starts_with("--exec-")) return execChildProcess(argc, argv);
    if (argc > 1 && std::string_view(argv[1]) == "--process-child") return childProcess(argc, argv);
    if (argc == 3 && std::string_view(argv[1]) == "--detached-child")
        return AtomicFile::write(argv[2], "ready") ? 0 : 1;

    const auto self = std::filesystem::absolute(argv[0]);
    const TempDirectory temp;
    testJsonValues();
    testJsonErrors();
    testJsonWriterErrors();
    testFloatCharsParse();
    testFloatCharsFormat();
    testJsonObjectArrayCopyAndMove();
    testUrlComponents();
    testUrlResolution();
    testQueryAndFileUrl(temp.path);
    testRegexAndGlob();
    testRegexComplexity();
    testBatchedFileWatch(temp.path);
    testAtomicFile(temp.path);
    testPathsAndHashes(self);
    testFileLock(temp.path);
    const auto endpoint = temp.path / "private" / "instance";
    testIpcJson(endpoint);
    testIpcConcurrent(endpoint, Framing::Newline);
    testIpcConcurrent(endpoint, Framing::LengthPrefixed);
#ifndef _WIN32
    testFragmentedLines(endpoint);
    testFragmentedLength(endpoint);
#endif
    testProcess(self, temp.path);
    testProcessExec(self, temp.path);
    testProcessExecBounds(self);
    testDetachedProcess(self, temp.path);
    testDetachedBurst(self, temp.path);
}
