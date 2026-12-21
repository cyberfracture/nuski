// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::core::dbus {
using Bytes = std::vector<std::uint8_t>;
inline constexpr std::size_t maxMessageSize = 16 * 1024 * 1024;
enum class Type : std::uint8_t { Call = 1, Return, Error, Signal };

// One complete D-Bus type. Arrays store their element signature even when empty.
struct Value {
    std::string signature;
    std::uint64_t bits{};
    std::string string;
    std::vector<Value> items;
    static Value number(char type, std::uint64_t value);
    static Value integer(std::int32_t value);
    static Value boolean(bool value);
    static Value real(double value);
    static Value text(std::string value, char type = 's');
    static Value array(std::string element, std::vector<Value> items = {});
    static Value structure(std::vector<Value> items);
    static Value variant(Value value);
    static Value entry(std::string key, Value value);
    std::int32_t asInt() const;
    double asDouble() const;
};
struct Message {
    Type type{Type::Call};
    std::uint8_t flags{};
    std::uint32_t serial{}, replySerial{};
    std::string path, interface, member, error, destination, sender;
    std::vector<Value> body;
    std::string signature() const;
    static Message call(std::string destination, std::string path, std::string interface,
                        std::string member, std::vector<Value> args = {});
    Message reply(std::vector<Value> result = {}) const;
};
bool validSignature(std::string_view signature);
Bytes encode(const Message&); // Empty on invalid input.
std::optional<Message> decode(std::span<const std::uint8_t> frame);

class StreamParser {
  public:
    // A malformed frame poisons the stream until reset.
    bool feed(std::span<const std::uint8_t> data, std::vector<Message>& out);
    void reset();

  private:
    Bytes pending_;
    std::size_t target_{16};
    bool failed_{};
};
struct UnixAddress {
    std::string name;
    bool abstract{};
};
std::vector<UnixAddress> parseUnixAddresses(std::string_view address);
std::optional<UnixAddress> parseUnixAddress(std::string_view address);
std::string externalAuth(std::uint32_t uid);
bool authAccepted(std::string_view line);
inline constexpr std::string_view beginSession = "BEGIN\r\n";
// Borrows a dedicated, authenticated bus socket after Hello. Bounded synchronous wait.
std::optional<std::uint32_t> queryPortalColorScheme(int fd);
} // namespace nuski::core::dbus
