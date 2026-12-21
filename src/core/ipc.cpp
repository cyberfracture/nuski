// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/ipc.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include "nuski/core/fs.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace nuski::core {
namespace {

using Path = std::filesystem::path;
using Clock = std::chrono::steady_clock;
constexpr auto limit = LocalSocket::maxMessageBytes;
constexpr std::size_t headerBytes = 4;

class Deadline {
public:
    explicit Deadline(int ms)
        : end_(ms < 0 ? Clock::time_point::max() : Clock::now() + std::chrono::milliseconds(ms)) {}

    int remaining() const {
        if (end_ == Clock::time_point::max()) return -1;
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(end_ - Clock::now()).count();
        return static_cast<int>(std::max(decltype(left){0}, left));
    }

private:
    Clock::time_point end_;
};

bool fail(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

bool fail(std::string* error, const std::error_code& status) {
    if (error) *error = status.message();
    return false;
}

struct IoResult {
    std::size_t count = 0;
    std::error_code error;
};

std::error_code timeout() { return std::make_error_code(std::errc::timed_out); }

#ifdef _WIN32
using Native = HANDLE;
const Native invalid = INVALID_HANDLE_VALUE;
void closeNative(Native fd) { CloseHandle(fd); }
#else
using Native = int;
constexpr Native invalid = -1;
void closeNative(Native fd) {
    const int saved = errno;
    ::close(fd);
    errno = saved;
}
#endif

class Handle {
public:
    explicit Handle(Native value = invalid) : value_(value) {}
    ~Handle() { if (*this) closeNative(value_); }
    Handle(Handle&& other) noexcept : value_(std::exchange(other.value_, invalid)) {}
    Handle& operator=(Handle&& other) noexcept {
        std::swap(value_, other.value_);
        return *this;
    }
    explicit operator bool() const { return value_ != invalid; }
    Native get() const { return value_; }

private:
    Native value_;
};

#ifdef _WIN32
std::error_code systemError(DWORD code = GetLastError()) {
    return {static_cast<int>(code), std::system_category()};
}

std::wstring pipeName(const Path& endpoint) {
    const auto& wide = endpoint.native();
    const std::string_view bytes(reinterpret_cast<const char*>(wide.data()),
                                 wide.size() * sizeof(wchar_t));
    const auto digest = sha256(bytes);
    return L"\\\\.\\pipe\\nuski-" + std::wstring(digest.begin(), digest.end());
}

class PipeSecurity {
public:
    PipeSecurity() { initialize(); }
    ~PipeSecurity() { if (descriptor_) LocalFree(descriptor_); }
    PipeSecurity(const PipeSecurity&) = delete;
    PipeSecurity& operator=(const PipeSecurity&) = delete;

    bool valid() const noexcept { return valid_; }
    SECURITY_ATTRIBUTES* attributes() noexcept { return valid_ ? &attributes_ : nullptr; }

private:
    void initialize() {
        HANDLE rawToken = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken)) return;
        Handle token(rawToken);
        DWORD bytes = 0;
        GetTokenInformation(token.get(), TokenUser, nullptr, 0, &bytes);
        if (bytes == 0) return;
        const auto units = (bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t);
        std::vector<std::max_align_t> storage(units);
        auto* tokenUser = reinterpret_cast<TOKEN_USER*>(storage.data());
        if (!GetTokenInformation(token.get(), TokenUser, tokenUser, bytes, &bytes)) return;
        char* ownerSid = nullptr;
        if (!ConvertSidToStringSidA(tokenUser->User.Sid, &ownerSid)) return;
        const auto sddl = std::string("O:") + ownerSid + "D:P(A;;GA;;;" + ownerSid + ")";
        const auto converted = ConvertStringSecurityDescriptorToSecurityDescriptorA(
            sddl.c_str(), SDDL_REVISION_1, &descriptor_, nullptr);
        LocalFree(ownerSid);
        if (!converted) return;
        attributes_.nLength = static_cast<DWORD>(sizeof(attributes_));
        attributes_.lpSecurityDescriptor = descriptor_;
        attributes_.bInheritHandle = FALSE;
        valid_ = true;
    }

    SECURITY_ATTRIBUTES attributes_{};
    PSECURITY_DESCRIPTOR descriptor_ = nullptr;
    bool valid_ = false;
};

Handle pipeInstance(const std::wstring& name, bool first, SECURITY_ATTRIBUTES* security) {
    const auto firstFlag = first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0;
    return Handle(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | firstFlag,
                                   PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_REJECT_REMOTE_CLIENTS,
                                   PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, security));
}

class AsyncOperation {
public:
    AsyncOperation() : event_(createEvent()) { operation.hEvent = event_.get(); }

    std::error_code complete(Native pipe, const Deadline& deadline, DWORD& count) {
        const auto wait = WaitForSingleObject(event_.get(), static_cast<DWORD>(deadline.remaining()));
        if (wait == WAIT_OBJECT_0)
            return GetOverlappedResult(pipe, &operation, &count, FALSE) ? std::error_code{} : systemError();
        const auto failure = wait == WAIT_TIMEOUT ? timeout() : systemError();
        CancelIoEx(pipe, &operation);
        // Reap cancellation before destroying the OVERLAPPED or the caller's buffer.
        if (GetOverlappedResult(pipe, &operation, &count, TRUE)) return {};
        return GetLastError() == ERROR_OPERATION_ABORTED ? failure : systemError();
    }

    explicit operator bool() const { return static_cast<bool>(event_); }
    OVERLAPPED operation{};

private:
    static Native createEvent() {
        const auto event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return event ? event : invalid;
    }

    Handle event_;
};

template<class Transfer>
IoResult transfer(Native pipe, const Deadline& deadline, Transfer operation) {
    AsyncOperation pending;
    if (!pending) return {0, systemError()};
    DWORD count = 0;
    if (operation(&pending.operation, &count)) return {count, {}};
    const auto error = GetLastError();
    if (error != ERROR_IO_PENDING) return {0, systemError(error)};
    auto status = pending.complete(pipe, deadline, count);
    return {count, status};
}

IoResult readBytes(Native pipe, char* data, std::size_t size, const Deadline& deadline) {
    return transfer(pipe, deadline, [&](OVERLAPPED* pending, DWORD* count) {
        return ReadFile(pipe, data, static_cast<DWORD>(size), count, pending);
    });
}

IoResult writeBytes(Native pipe, std::string_view data, const Deadline& deadline) {
    return transfer(pipe, deadline, [&](OVERLAPPED* pending, DWORD* count) {
        return WriteFile(pipe, data.data(), static_cast<DWORD>(data.size()), count, pending);
    });
}

Handle connectTo(const Path& endpoint, const Deadline& deadline, std::string* error) {
    const auto name = pipeName(endpoint);
    constexpr DWORD flags =
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION;
    for (;;) {
        Handle pipe(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                OPEN_EXISTING, flags, nullptr));
        if (pipe) return pipe;
        if (GetLastError() != ERROR_PIPE_BUSY) break;
        const auto left = deadline.remaining();
        const DWORD wait = left < 0 ? NMPWAIT_WAIT_FOREVER : static_cast<DWORD>(left);
        if (left == 0) {
            fail(error, timeout());
            return Handle();
        }
        if (!WaitNamedPipeW(name.c_str(), wait)) break;
    }
    fail(error, systemError());
    return Handle();
}

std::error_code waitConnection(Native pipe, const Deadline& deadline) {
    AsyncOperation pending;
    if (!pending) return systemError();
    if (ConnectNamedPipe(pipe, &pending.operation)) return {};
    const auto error = GetLastError();
    if (error == ERROR_PIPE_CONNECTED) return {};
    if (error != ERROR_IO_PENDING) return systemError(error);
    DWORD count = 0;
    return pending.complete(pipe, deadline, count);
}
#else
std::error_code systemError(int code = errno) { return {code, std::generic_category()}; }

bool wouldBlock(int code) { return code == EAGAIN || code == EWOULDBLOCK; }

#ifndef __linux__
bool configureSocket(Native socket) {
    const int enabled = 1;
    const int flags = ::fcntl(socket, F_GETFL, 0);
    return flags != -1
        && ::fcntl(socket, F_SETFD, FD_CLOEXEC) == 0
        && ::fcntl(socket, F_SETFL, flags | O_NONBLOCK) == 0
        && ::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) == 0;
}
#endif

Handle newSocket(std::string* error) {
#ifdef __linux__
    Handle socket(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    if (socket) return socket;
    fail(error, systemError());
    return Handle();
#else
    Handle socket(::socket(AF_UNIX, SOCK_STREAM, 0));
    if (socket && configureSocket(socket.get())) return socket;
    const int code = errno;
    fail(error, systemError(code));
    return Handle();
#endif
}

Handle newProbeSocket() {
#ifdef __linux__
    return Handle(::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
#else
    Handle socket(::socket(AF_UNIX, SOCK_DGRAM, 0));
    if (socket && configureSocket(socket.get())) return socket;
    return Handle();
#endif
}

bool isStaleSocket(const Path& path, const sockaddr_un& address) {
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0 || !S_ISSOCK(info.st_mode)) return false;
    auto probe = newProbeSocket();
    if (!probe) return false;
    const int rc = ::connect(probe.get(), reinterpret_cast<const sockaddr*>(&address),
                             sizeof(address));
    if (rc == 0) return false;
    return errno == ECONNREFUSED;
}

bool bindWithStaleRecovery(Native fd, const Path& path, const sockaddr_un& address,
                           std::string* error) {
    const auto* rawAddr = reinterpret_cast<const sockaddr*>(&address);
    if (::bind(fd, rawAddr, sizeof(address)) == 0) return true;
    const int bindErr = errno;
    if (bindErr != EADDRINUSE || !isStaleSocket(path, address)) {
        return fail(error, systemError(bindErr));
    }
    if (::unlink(path.c_str()) != 0 && errno != ENOENT) {
        return fail(error, systemError());
    }
    if (::bind(fd, rawAddr, sizeof(address)) == 0) return true;
    return fail(error, systemError());
}

std::error_code waitFor(Native socket, short events, const Deadline& deadline) {
    pollfd descriptor{socket, events, 0};
    for (;;) {
        const auto ready = ::poll(&descriptor, 1, deadline.remaining());
        if (ready > 0) return {};
        if (ready == 0) return timeout();
        if (errno != EINTR) return systemError();
    }
}

template<class Transfer>
IoResult transfer(Native socket, short events, const Deadline& deadline, Transfer operation) {
    for (;;) {
        const auto count = operation();
        if (count >= 0) return {static_cast<std::size_t>(count), {}};
        if (errno == EINTR) continue;
        if (!wouldBlock(errno)) return {0, systemError()};
        if (const auto status = waitFor(socket, events, deadline)) return {0, status};
    }
}

IoResult readBytes(Native socket, char* data, std::size_t size, const Deadline& deadline) {
    return transfer(socket, POLLIN, deadline, [&] { return ::recv(socket, data, size, 0); });
}

IoResult writeBytes(Native socket, std::string_view data, const Deadline& deadline) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    return transfer(socket, POLLOUT, deadline,
                    [&] { return ::send(socket, data.data(), data.size(), flags); });
}

std::optional<sockaddr_un> addressFor(const Path& endpoint, std::string* error) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto& path = endpoint.native();
    if (!endpoint.is_absolute() || endpoint.filename().empty() || path.size() >= sizeof(address.sun_path)
        || path.find('\0') != std::string::npos) {
        fail(error, "Invalid Unix socket path");
        return std::nullopt;
    }
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
#ifdef __APPLE__
    address.sun_len = sizeof(address);
#endif
    return address;
}

bool privateDirectory(const Path& path, std::string* error, bool create) {
    struct stat info{};
    if (create && ::mkdir(path.c_str(), 0700) < 0 && errno != EEXIST)
        return fail(error, systemError());
    if (::lstat(path.c_str(), &info) < 0) return fail(error, systemError());
    if (!S_ISDIR(info.st_mode) || info.st_uid != geteuid() || (info.st_mode & 0777) != 0700)
        return fail(error, "Unix socket directory must be owned by this user with mode 0700");
    return true;
}

std::error_code finishConnect(Native fd, const Deadline& deadline) {
    if (auto status = waitFor(fd, POLLOUT, deadline)) return status;
    int code = 0;
    socklen_t size = sizeof(code);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &code, &size) != 0) return systemError();
    return systemError(code);
}

bool sameUserPeer(Native socket, std::string* error) {
#ifdef __linux__
    ucred credentials{};
    socklen_t size = sizeof(credentials);
    if (::getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0)
        return fail(error, systemError());
    if (size != sizeof(credentials)) return fail(error, "IPC peer credential size mismatch");
    if (credentials.uid != ::geteuid()) return fail(error, "IPC peer belongs to a different user");
    return true;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) \
    || defined(__DragonFly__)
    uid_t peerUid = 0;
    gid_t peerGid = 0;
    if (::getpeereid(socket, &peerUid, &peerGid) != 0) return fail(error, systemError());
    if (peerUid != ::geteuid()) return fail(error, "IPC peer belongs to a different user");
    return true;
#else
    (void)socket;
    return fail(error, "IPC peer credential verification is unsupported");
#endif
}

std::error_code startConnect(Native fd, const sockaddr_un& address, const Deadline& deadline) {
    for (;;) {
        if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0) return {};
        if (errno == EINPROGRESS || errno == EINTR) return finishConnect(fd, deadline);
        if (!wouldBlock(errno)) return systemError();
        const auto left = deadline.remaining();
        if (left == 0) return timeout();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

Handle connectTo(const Path& endpoint, const Deadline& deadline, std::string* error) {
    auto address = addressFor(endpoint, error);
    if (!address || !privateDirectory(endpoint.parent_path(), error, false)) return Handle();
    auto socket = newSocket(error);
    if (!socket) return socket;
    if (auto status = startConnect(socket.get(), *address, deadline)) {
        fail(error, status);
        return Handle();
    }
    return socket;
}

bool isTransientAcceptError(int code) noexcept {
    return code == EINTR || code == ECONNABORTED || code == EPROTO || code == ECONNRESET;
}

Handle acceptSocket(Native listener) {
#ifdef __linux__
    return Handle(::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK));
#else
    Handle socket(::accept(listener, nullptr, nullptr));
    if (socket && !configureSocket(socket.get())) return Handle{};
    return socket;
#endif
}

Handle acceptFrom(Native listener, const Deadline& deadline, std::string* error) {
    for (;;) {
        auto socket = acceptSocket(listener);
        if (socket) return socket;
        const int code = errno;
        if (isTransientAcceptError(code)) continue;
        const auto status = wouldBlock(code) ? waitFor(listener, POLLIN, deadline)
                                             : systemError(code);
        if (status) {
            fail(error, status);
            return Handle();
        }
    }
}
#endif

std::string makeFrame(std::string_view message, Framing framing) {
    std::string frame;
    if (framing == Framing::LengthPrefixed) {
        for (std::size_t i = 0; i < headerBytes; ++i)
            frame += static_cast<char>((message.size() >> (8 * i)) & 0xFF);
        frame += message;
    } else {
        frame.assign(message);
        frame += '\n';
    }
    return frame;
}

std::optional<std::size_t> frameLength(std::string_view buffer, Framing framing, std::size_t& scanned) {
    if (framing == Framing::Newline) {
        const auto newline = buffer.find('\n', scanned);
        if (newline != std::string_view::npos) return newline;
        scanned = buffer.size();
        if (scanned > limit) return scanned;
        return std::nullopt;
    }
    if (buffer.size() < headerBytes) return std::nullopt;
    std::size_t size = 0;
    for (std::size_t i = 0; i < headerBytes; ++i)
        size |= static_cast<std::size_t>(static_cast<unsigned char>(buffer[i])) << (8 * i);
    return size;
}

bool writeFrame(Native pipe, std::string_view frame, const Deadline& deadline, std::string* error) {
    while (!frame.empty()) {
        auto result = writeBytes(pipe, frame, deadline);
        if (result.error) return fail(error, result.error);
        if (!result.count) return fail(error, "Socket closed while sending");
        frame.remove_prefix(result.count);
    }
    return true;
}

} // namespace

struct LocalSocket::Connection {
    Connection(Handle handle, Framing mode) : socket(std::move(handle)), framing(mode) {}

    bool tooLong(const std::optional<std::size_t>& size) const {
        return size && *size > limit;
    }

    bool complete(const std::optional<std::size_t>& size, std::size_t prefix,
                  std::size_t suffix) const {
        return size && input.size() >= prefix + *size + suffix;
    }

    ReceiveResult rejectTooLong() {
        readFailed = true;
        input.clear();
        scanned = 0;
        return {ReceiveStatus::TooLong, {}, "IPC message exceeds 4 MiB"};
    }

    ReceiveResult takeMessage(std::size_t size, std::size_t prefix, std::size_t suffix) {
        auto message = input.substr(prefix, size);
        input.erase(0, prefix + size + suffix);
        scanned = 0;
        return {ReceiveStatus::Ok, std::move(message), {}};
    }

    ReceiveResult rejectIoError(const std::error_code& error) {
        readFailed = true;
        return {ReceiveStatus::Closed, {}, error.message()};
    }

    ReceiveResult rejectEndOfStream() {
        readFailed = true;
        const auto message = input.empty() ? "Socket closed" : "Socket closed mid-frame";
        return {ReceiveStatus::Closed, {}, message};
    }

    std::size_t frameSuffix() const {
        return framing == Framing::Newline ? 1u : 0u;
    }

    ReceiveResult read(const Deadline& deadline) {
        std::array<char, 16384> chunk{};
        const auto prefix = framing == Framing::LengthPrefixed ? headerBytes : 0;
        const auto suffix = frameSuffix();
        for (;;) {
            const auto size = frameLength(input, framing, scanned);
            if (tooLong(size)) return rejectTooLong();
            if (complete(size, prefix, suffix)) return takeMessage(*size, prefix, suffix);
            auto result = readBytes(socket.get(), chunk.data(), chunk.size(), deadline);
            input.append(chunk.data(), result.count);
            if (result.error == timeout()) return {ReceiveStatus::Timeout, {}, {}, !input.empty()};
            if (result.error) return rejectIoError(result.error);
            if (!result.count) return rejectEndOfStream();
        }
    }

    Handle socket;
    Framing framing;
    std::mutex reader;
    std::mutex writer;
    std::string input;
    std::size_t scanned = 0;
    bool writeFailed = false;
    bool readFailed = false;
};

struct LocalServer::Listener {
#ifdef _WIN32
    bool start(const Path& path, std::string* error) {
        if (!security.valid()) return fail(error, "Failed to create owner-only pipe security");
        name = pipeName(path);
        socket = pipeInstance(name, true, security.attributes());
        if (!socket) return fail(error, systemError());
        // Some implementations accept a second FILE_FLAG_FIRST_PIPE_INSTANCE.
        // Only check the initial bind. Accepting clients creates more instances.
        DWORD instances = 0;
        if (GetNamedPipeHandleStateW(socket.get(), nullptr, &instances, nullptr, nullptr, nullptr, 0)
            && instances > 1)
            return fail(error, "Local endpoint is already in use");
        return true;
    }

    Handle acceptClient(const Deadline& deadline, std::string* error) {
        if (auto status = waitConnection(socket.get(), deadline)) {
            if (status.value() == ERROR_NO_DATA) DisconnectNamedPipe(socket.get());
            fail(error, status);
            return Handle{};
        }
        auto next = pipeInstance(name, false, security.attributes());
        if (!next) {
            fail(error, systemError());
            DisconnectNamedPipe(socket.get());
            return Handle{};
        }
        auto client = std::move(socket);
        socket = std::move(next);
        return client;
    }
#else
    ~Listener() {
        if (bound) ::unlink(endpoint.c_str());
    }

    bool bindEndpoint(const Path& path, std::string* error) {
        auto address = addressFor(path, error);
        if (!address || !privateDirectory(path.parent_path(), error, true)) return false;
        endpoint = path;
        socket = newSocket(error);
        if (!socket) return false;
        // The temporary listener owns rollback only after a successful bind.
        bound = bindWithStaleRecovery(socket.get(), endpoint, *address, error);
        return bound;
    }

    bool start(const Path& path, std::string* error) {
        if (!bindEndpoint(path, error)) return false;
        if (::chmod(endpoint.c_str(), 0600) != 0 || ::listen(socket.get(), SOMAXCONN) != 0)
            return fail(error, systemError());
        return true;
    }

    Handle acceptClient(const Deadline& deadline, std::string* error) {
        auto client = acceptFrom(socket.get(), deadline, error);
        if (client && !sameUserPeer(client.get(), error)) return Handle{};
        return client;
    }
#endif

    Handle socket;
    Framing framing;
#ifdef _WIN32
    std::wstring name;
    PipeSecurity security;
#else
    Path endpoint;
    bool bound = false;
#endif
};

LocalSocket::LocalSocket() = default;
LocalSocket::~LocalSocket() = default;
LocalSocket::LocalSocket(LocalSocket&&) noexcept = default;
LocalSocket& LocalSocket::operator=(LocalSocket&&) noexcept = default;

bool LocalSocket::connect(const Path& endpoint, Framing framing, int timeoutMs, std::string* error) {
    if (error) error->clear();
    if (isOpen()) return fail(error, "Socket is already open");
    if (endpoint.empty()) return fail(error, "An endpoint is required");
    auto socket = connectTo(endpoint, Deadline(timeoutMs), error);
    if (!socket) return false;
    connection_ = std::make_unique<Connection>(std::move(socket), framing);
    return true;
}

void LocalSocket::close() noexcept { connection_.reset(); }
bool LocalSocket::isOpen() const noexcept { return static_cast<bool>(connection_); }

bool LocalSocket::send(std::string_view message, int timeoutMs, std::string* error) {
    if (error) error->clear();
    if (!connection_) return fail(error, "Socket is closed");
    if (message.size() > limit) return fail(error, "IPC message exceeds 4 MiB");
    auto& connection = *connection_;
    if (connection.framing == Framing::Newline && message.find('\n') != std::string_view::npos)
        return fail(error, "Newline-framed message contains a newline");
    const auto frame = makeFrame(message, connection.framing);
    const std::lock_guard lock(connection.writer);
    if (connection.writeFailed) return fail(error, "Socket write failed previously");
    connection.writeFailed = !writeFrame(connection.socket.get(), frame, Deadline(timeoutMs), error);
    return !connection.writeFailed;
}

std::optional<std::string> LocalSocket::receive(int timeoutMs, std::string* error) {
    if (error) error->clear();
    auto result = receiveResult(timeoutMs);
    if (result.status == ReceiveStatus::Ok) return std::move(result.payload);
    if (error && result.status == ReceiveStatus::Timeout) *error = timeout().message();
    if (error && result.status != ReceiveStatus::Timeout) *error = std::move(result.error);
    return std::nullopt;
}

ReceiveResult LocalSocket::receiveResult(int timeoutMs) {
    if (!connection_) return {ReceiveStatus::Closed, {}, "Socket is closed"};
    auto& connection = *connection_;
    const std::lock_guard lock(connection.reader);
    if (connection.readFailed) return {ReceiveStatus::Closed, {}, "Socket read failed previously"};
    return connection.read(Deadline(timeoutMs));
}

bool LocalSocket::sendJson(const JsonValue& value, int timeoutMs, std::string* error) {
    return send(value.serialize(), timeoutMs, error);
}

std::optional<JsonValue> LocalSocket::receiveJson(int timeoutMs, std::string* error) {
    auto message = receive(timeoutMs, error);
    if (!message) return std::nullopt;
    ParseError parseError;
    auto value = JsonValue::parse(*message, &parseError);
    if (!value) fail(error, std::move(parseError.message));
    return value;
}

LocalServer::LocalServer() = default;
LocalServer::~LocalServer() = default;

bool LocalServer::listen(const Path& endpoint, Framing framing, std::string* error) {
    if (error) error->clear();
    if (isListening()) return fail(error, "Server is already listening");
    if (endpoint.empty()) return fail(error, "An endpoint is required");
    auto listener = std::make_unique<Listener>();
    listener->framing = framing;
    if (!listener->start(endpoint, error)) return false;
    listener_ = std::move(listener);
    return true;
}

std::optional<LocalSocket> LocalServer::accept(int timeoutMs, std::string* error) {
    if (error) error->clear();
    if (!listener_) {
        fail(error, "Server is closed");
        return std::nullopt;
    }
    const Deadline deadline(timeoutMs);
    auto client = listener_->acceptClient(deadline, error);
    if (!client) return std::nullopt;
    LocalSocket socket;
    socket.connection_ = std::make_unique<LocalSocket::Connection>(std::move(client), listener_->framing);
    return socket;
}

void LocalServer::close() noexcept { listener_.reset(); }
bool LocalServer::isListening() const noexcept { return static_cast<bool>(listener_); }

} // namespace nuski::core
