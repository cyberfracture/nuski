#include "nuski/core/ipc.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include "nuski/core/fs.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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
void closeNative(Native fd) { ::close(fd); }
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

Handle pipeInstance(const std::wstring& name, bool first) {
    const auto firstFlag = first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0;
    return Handle(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | firstFlag,
                                   PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_REJECT_REMOTE_CLIENTS,
                                   PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, nullptr));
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
    for (;;) {
        Handle pipe(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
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
    return ::fcntl(socket, F_SETFD, FD_CLOEXEC) == 0
        && ::fcntl(socket, F_SETFL, O_NONBLOCK) == 0
        && ::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) == 0;
}
#endif

Handle newSocket(std::string* error) {
#ifdef __linux__
    Handle socket(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    if (socket) return socket;
#else
    Handle socket(::socket(AF_UNIX, SOCK_STREAM, 0));
    if (socket && configureSocket(socket.get())) return socket;
#endif
    fail(error, systemError());
    return Handle();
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

Handle acceptFrom(Native listener, const Deadline& deadline, std::string* error) {
    for (;;) {
#ifdef __linux__
        Handle socket(::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK));
        if (socket) return socket;
#else
        Handle socket(::accept(listener, nullptr, nullptr));
        if (socket && configureSocket(socket.get())) return socket;
#endif
        if (errno == EINTR || errno == ECONNABORTED) continue;
        const auto status = wouldBlock(errno) ? waitFor(listener, POLLIN, deadline) : systemError();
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

    std::optional<std::string> read(const Deadline& deadline, std::string* error) {
        std::array<char, 16384> chunk{};
        const auto prefix = framing == Framing::LengthPrefixed ? headerBytes : 0;
        const auto suffix = framing == Framing::Newline ? 1u : 0u;
        for (;;) {
            const auto size = frameLength(input, framing, scanned);
            if (size && *size > limit) {
                readFailed = true;
                input.clear();
                fail(error, "IPC message exceeds 4 MiB");
                return std::nullopt;
            }
            if (size && input.size() >= prefix + *size + suffix) {
                auto message = input.substr(prefix, *size);
                input.erase(0, prefix + *size + suffix);
                scanned = 0;
                return message;
            }
            if (!readMore(chunk, deadline, error)) return std::nullopt;
        }
    }

    bool readMore(std::array<char, 16384>& chunk, const Deadline& deadline, std::string* error) {
        auto result = readBytes(socket.get(), chunk.data(), chunk.size(), deadline);
        if (result.error) {
            readFailed = result.error != timeout();
            return fail(error, result.error);
        }
        if (!result.count) {
            readFailed = true;
            return fail(error, input.empty() ? "Socket closed" : "Socket closed mid-frame");
        }
        input.append(chunk.data(), result.count);
        return true;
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
    ~Listener() {
#ifndef _WIN32
        if (bound) ::unlink(endpoint.c_str());
#endif
    }

    bool start(const Path& path, std::string* error) {
#ifdef _WIN32
        name = pipeName(path);
        socket = pipeInstance(name, true);
        if (!socket) return fail(error, systemError());
#else
        auto address = addressFor(path, error);
        if (!address || !privateDirectory(path.parent_path(), error, true)) return false;
        endpoint = path;
        socket = newSocket(error);
        if (!socket) return false;
        const auto fd = socket.get();
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&*address), sizeof(*address)) != 0)
            return fail(error, systemError());
        bound = true;
        if (::chmod(path.c_str(), 0600) != 0 || ::listen(fd, SOMAXCONN) != 0)
            return fail(error, systemError());
#endif
        return true;
    }

    Handle socket;
    Framing framing;
#ifdef _WIN32
    std::wstring name;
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
    if (!connection_) {
        fail(error, "Socket is closed");
        return std::nullopt;
    }
    auto& connection = *connection_;
    const std::lock_guard lock(connection.reader);
    if (connection.readFailed) {
        fail(error, "Socket read failed previously");
        return std::nullopt;
    }
    return connection.read(Deadline(timeoutMs), error);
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
#ifdef _WIN32
    if (auto status = waitConnection(listener_->socket.get(), deadline)) {
        if (status.value() == ERROR_NO_DATA) DisconnectNamedPipe(listener_->socket.get());
        fail(error, status);
        return std::nullopt;
    }
    auto next = pipeInstance(listener_->name, false);
    if (!next) {
        fail(error, systemError());
        DisconnectNamedPipe(listener_->socket.get());
        return std::nullopt;
    }
    auto client = std::move(listener_->socket);
    listener_->socket = std::move(next);
#else
    auto client = acceptFrom(listener_->socket.get(), deadline, error);
    if (!client) return std::nullopt;
#endif
    LocalSocket socket;
    socket.connection_ = std::make_unique<LocalSocket::Connection>(std::move(client), listener_->framing);
    return socket;
}

void LocalServer::close() noexcept { listener_.reset(); }
bool LocalServer::isListening() const noexcept { return static_cast<bool>(listener_); }

} // namespace nuski::core
