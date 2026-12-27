// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/crypto.h>
#include <nuski/core/json.h>
#include <nuski/core/thread_pool.h>
#include <nuski/core/unicode_norm.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <set>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace nuski;
using namespace nuski::core;

namespace {

void check(bool success, const char* expression,
           std::source_location where = std::source_location::current()) {
    if (success) return;
    std::cerr << where.file_name() << ':' << where.line() << ": " << expression << '\n';
    std::abort();
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression)

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

template<class Fn>
bool throwsInvalid(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

void testJsonParseOptions() {
    ParseError error;
    JsonParseOptions strict;
    strict.rejectDuplicateKeys = true;
    CHECK(!JsonValue::parse(R"({"a":1,"a":2})", strict, &error));
    CHECK(error.message.find("Duplicate") != std::string::npos);
    CHECK(!JsonValue::parse(R"({"outer":{"x":1,"x":2}})", strict));
    CHECK(!JsonValue::parse(R"({"a":1,"\u0061":2})", strict));
    const auto legacy = JsonValue::parse(R"({"a":1,"a":2})");
    CHECK(legacy && legacy->serialize() == R"({"a":2})");
    JsonParseOptions permissive;
    CHECK(JsonValue::parse(R"({"a":1,"a":2})", permissive)->serialize() == R"({"a":2})");

    JsonParseOptions shallow;
    shallow.maxDepth = 2;
    CHECK(JsonValue::parse("[[1]]", shallow));
    CHECK(!JsonValue::parse("[[[]]]", shallow, &error));
    CHECK(error.message.find("depth") != std::string::npos);
    std::string nested64(64, '[');
    nested64.append(64, ']');
    CHECK(JsonValue::parse(nested64, JsonParseOptions{}));
    CHECK(!JsonValue::parse('[' + nested64 + ']', JsonParseOptions{}));
    std::string nested128(128, '[');
    nested128.append(128, ']');
    CHECK(JsonValue::parse(nested128));
}

void testThreadPoolStackSize() {
    {
        ThreadPool pool(1);
        CHECK(pool.submit([] { return 7; }).get() == 7);
    }
    {
        constexpr std::size_t stackSize = 8 * 1024 * 1024;
        ThreadPool pool(2, 32, stackSize);
        std::vector<Future<int>> futures;
        for (int i = 0; i < 16; ++i) futures.push_back(pool.submit([i] { return i * 2; }));
        for (int i = 0; i < 16; ++i) CHECK(futures[static_cast<std::size_t>(i)].get() == i * 2);
    }
    {
        SerialLane lane(8, 8 * 1024 * 1024);
        CHECK(lane.submit([] { return 11; }).get() == 11);
    }
}

void testSha256() {
    const std::string lastPayloadByte(55, 'a');
    constexpr std::string_view expected = "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318";
    CHECK(sha256Hex(lastPayloadByte) == expected);
    CHECK(sha256(lastPayloadByte) == expected);
    CHECK(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const auto digest = sha256(bytes("abc"));
    CHECK(digest.size() == 32);
    CHECK(digest[0] == 0xba && digest[31] == 0xad);
    constexpr std::string_view multiBlock =
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(sha256Hex(multiBlock) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    const std::string million(1000000, 'a');
    constexpr std::array<std::size_t, 7> chunks{1, 3, 64, 65, 7, 128, 17};
    Sha256 streaming;
    std::size_t offset = 0;
    for (std::size_t step = 0; offset < million.size(); ++step) {
        const auto count = std::min(chunks[step % chunks.size()], million.size() - offset);
        streaming.update(std::string_view(million).substr(offset, count));
        offset += count;
    }
    CHECK(streaming.finalHex() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK(streaming.finalBytes() == streaming.finalBytes());
}

void testBase64() {
    CHECK(base64Encode(bytes("")).empty());
    CHECK(base64Encode(bytes("f")) == "Zg==");
    CHECK(base64Encode(bytes("fo")) == "Zm8=");
    CHECK(base64Encode(bytes("foo")) == "Zm9v");
    CHECK(base64Encode(bytes("foob")) == "Zm9vYg==");
    CHECK(base64Encode(bytes("fooba")) == "Zm9vYmE=");
    CHECK(base64Encode(bytes("foobar")) == "Zm9vYmFy");

    std::vector<std::uint8_t> binary(256);
    for (std::size_t i = 0; i < binary.size(); ++i) binary[i] = static_cast<std::uint8_t>(i);
    const auto roundTrip = base64Decode(base64Encode(binary));
    CHECK(roundTrip && *roundTrip == binary);
    CHECK(base64Decode("").value().empty());
    CHECK(*base64Decode("Zg==") == std::vector<std::uint8_t>{'f'});
    CHECK((*base64Decode("Zm8=") == std::vector<std::uint8_t>{'f', 'o'}));
    for (auto bad : {"Zg", "Z", "Z==", "Zg=", "Zg==x", "Zm9v====", "Zm9 v", "Zm9_",
                     "Zh==", "Zm9="})
        CHECK(!base64Decode(bad));
}

bool lowercaseHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

bool uuidHyphenPosition(std::size_t index) {
    return index == 8 || index == 13 || index == 18 || index == 23;
}

bool uuidVariant(char c) {
    return c == '8' || c == '9' || c == 'a' || c == 'b';
}

bool validUuidShape(const std::string& id) {
    if (id.size() != 36) return false;
    for (std::size_t i = 0; i < id.size(); ++i) {
        const bool hyphen = uuidHyphenPosition(i);
        if (hyphen && id[i] != '-') return false;
        if (!hyphen && !lowercaseHex(id[i])) return false;
    }
    return id[14] == '4' && uuidVariant(id[19]);
}

void testUuidV4() {
    std::set<std::string> ids;
    for (int iteration = 0; iteration < 64; ++iteration) {
        const auto id = uuidV4();
        CHECK(validUuidShape(id));
        CHECK(ids.insert(id).second);
    }
}

void testUtf8Validation() {
    CHECK(isValidUtf8(""));
    CHECK(isValidUtf8("plain ASCII"));
    CHECK(isValidUtf8("\xC2\xA2\xE2\x82\xAC\xF0\x9F\x98\x83"));
    CHECK(isValidUtf8("\xF4\x8F\xBF\xBF"));
    const std::string boundaries = "\xC2\x80\xDF\xBF\xE0\xA0\x80\xED\x9F\xBF"
                                   "\xEE\x80\x80\xEF\xBF\xBF\xF0\x90\x80\x80\xF4\x8F\xBF\xBF";
    CHECK(isValidUtf8(boundaries));
    const auto encoded = JsonValue(boundaries).serialize();
    CHECK(encoded == '"' + boundaries + '"');
    CHECK(JsonValue::parse(encoded));
    const std::array invalid{
        std::string_view("\xC0\xAF", 2), std::string_view("\xE0\x80\xAF", 3),
        std::string_view("\xED\xA0\x80", 3), std::string_view("\xF4\x90\x80\x80", 4),
        std::string_view("\x80", 1), std::string_view("\xC2", 1),
        std::string_view("a\xE2\x82", 3), std::string_view("\xF5\x80\x80\x80", 4),
    };
    for (const auto text : invalid) {
        CHECK(!isValidUtf8(text));
        CHECK(!JsonValue::parse('"' + std::string(text) + '"'));
        CHECK(throwsInvalid([&] { JsonValue(text).serialize(); }));
        CHECK(throwsInvalid([&] { normalizeNfc(text); }));
    }
}

void testNormalization() {
    CHECK(normalizeNfc("e\u0301") == "\u00e9");
    CHECK(normalizeNfc("e\u0301\u0327") == "\u0229\u0301");
    CHECK(normalizeNfc("e\u0327\u0301") == "\u0229\u0301");
    CHECK(normalizeNfc("a\u0315\u0300") == "\u00e0\u0315");
    CHECK(normalizeNfc("\u1100\u1161\u11A8") == "\uAC01");
    CHECK(normalizeNfc("\u1102\u1161") == "\uB098");
    CHECK(normalizeNfc("\uAC01") == "\uAC01");
    CHECK(normalizeNfkc("\uFB01") == "fi");
    CHECK(normalizeNfkc("\u212A") == "K");
    CHECK(normalizeNfkc("\u2460") == "1");
    CHECK(normalizeNfkc("\uFF21\uFF41") == "Aa");
    CHECK(normalizeNfc("\u0308\u0301") == "\u0308\u0301");
    CHECK(normalizeNfc("\u0F73") == "\u0F71\u0F72");
    CHECK(normalizeNfkc("\u2126") == "\u03A9");
    CHECK(normalizeNfkc("\U0001D7CE") == "0");
    CHECK(normalizeNfkc("e\u0301\u0327") == "\u0229\u0301");
    const std::string_view overlong("\xC0\xAF", 2);
    CHECK(throwsInvalid([&] { normalizeNfc(overlong); }));
    CHECK(throwsInvalid([&] { normalizeNfkc(overlong); }));
}

void testCaseMappingAndCategories() {
    CHECK(caseFold("Stra\u00dfe") == "strasse");
    CHECK(caseFold("\u0130") == "i\u0307");
    CHECK(caseFold("\u03A3\u03C3\u03C2") == "\u03c3\u03c3\u03c3");
    CHECK(toLower("A\u03a31") == "a\u03c21");
    CHECK(toLower("A\u03a3A") == "a\u03c3a");
    CHECK(toLower("A\u03a3.A") == "a\u03c3.a");
    CHECK(toLower("A\u03a3.") == "a\u03c2.");
    CHECK(toLower("\u0130") == "i\u0307");
    CHECK(isLetterOrNumber(U'A'));
    CHECK(isLetterOrNumber(U'\u03b1'));
    CHECK(isLetterOrNumber(U'\u0663'));
    CHECK(isLetterOrNumber(U'\u2165'));
    CHECK(!isLetterOrNumber(U'_'));
    CHECK(!isLetterOrNumber(U'\u0301'));
    CHECK(!isLetterOrNumber(U'\u0378'));
    CHECK(!isLetterOrNumber(static_cast<char32_t>(0x110000)));
}

void testTruncateUtf8() {
    constexpr std::string_view text = "h\u00e9lo";
    CHECK(text.size() == 5);
    CHECK(truncateUtf8Bytes(text, 0).empty());
    CHECK(truncateUtf8Bytes(text, 1) == "h");
    CHECK(truncateUtf8Bytes(text, 2) == "h");
    CHECK(truncateUtf8Bytes(text, 3) == "h\u00e9");
    CHECK(truncateUtf8Bytes(text, 4) == "h\u00e9l");
    CHECK(truncateUtf8Bytes(text, 5) == text);
    CHECK(truncateUtf8Bytes(text, 99) == text);
    const std::string_view invalid("\xC0\xAF", 2);
    CHECK(throwsInvalid([&] { truncateUtf8Bytes(invalid, 2); }));
}

} // namespace

int main() {
    testJsonParseOptions();
    testThreadPoolStackSize();
    testSha256();
    testBase64();
    testUuidV4();
    testUtf8Validation();
    testNormalization();
    testCaseMappingAndCategories();
    testTruncateUtf8();
    std::cout << "test_core_crypto_unicode passed\n";
}
