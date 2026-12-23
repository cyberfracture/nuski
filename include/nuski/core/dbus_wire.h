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
inline constexpr std::size_t maxUnixFds = 16;
enum class Type : std::uint8_t { Call = 1, Return, Error, Signal };

class OwnedFd {
  public:
    OwnedFd() noexcept = default;
    explicit OwnedFd(int fd) noexcept : fd_(fd) {}
    OwnedFd(const OwnedFd&) = delete;
    OwnedFd& operator=(const OwnedFd&) = delete;
    OwnedFd(OwnedFd&& other) noexcept : fd_(other.release()) {}
    OwnedFd& operator=(OwnedFd&& other) noexcept;
    ~OwnedFd();
    [[nodiscard]] int get() const noexcept { return fd_; }
    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }
    [[nodiscard]] int release() noexcept;
    [[nodiscard]] static OwnedFd duplicate(int fd) noexcept;

  private:
    int fd_{-1};
};

// One complete D-Bus type. Arrays store their element signature even when empty.
struct Value {
    std::string signature;
    std::uint64_t bits{};
    std::string string;
    std::vector<Value> items;
    static Value number(char type, std::uint64_t value);
    static Value integer(std::int32_t value);
    static Value unixFd(std::uint32_t index);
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
    Message() = default;
    // Copies duplicate descriptors. Move to transfer ownership without duplicating.
    Message(const Message&);
    Message& operator=(const Message&);
    Message(Message&&) noexcept = default;
    Message& operator=(Message&&) noexcept = default;
    Type type{Type::Call};
    std::uint8_t flags{};
    std::uint32_t serial{}, replySerial{};
    std::string path, interface, member, error, destination, sender;
    std::vector<Value> body;
    std::vector<OwnedFd> fds;
    std::string signature() const;
    static Message call(std::string destination, std::string path, std::string interface,
                        std::string member, std::vector<Value> args = {});
    Message reply(std::vector<Value> result = {}) const;
};
bool validSignature(std::string_view signature);
Bytes encode(const Message&); // Empty on invalid input.
// Takes ownership of exactly the descriptors announced in this frame.
std::optional<Message> decode(std::span<const std::uint8_t> frame, std::vector<OwnedFd> fds = {});

class StreamParser {
  public:
    // A malformed frame poisons the stream until reset.
    bool feed(std::span<const std::uint8_t> data, std::vector<Message>& out);
    // Limit recvmsg to bytesNeeded() so rights cannot cross frame boundaries.
    [[nodiscard]] std::size_t bytesNeeded() const noexcept { return target_ - pending_.size(); }
    bool feed(std::span<const std::uint8_t> data, std::vector<Message>& out,
              std::vector<OwnedFd>& frameFds);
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
