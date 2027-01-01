// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/single_instance.h"
#include "nuski/core/file_lock.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <deque>
#include <system_error>
#include <thread>
#include <utility>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nuski::core {
namespace {

using Clock = std::chrono::steady_clock;
using Path = std::filesystem::path;
using namespace std::chrono_literals;
constexpr auto framing = Framing::LengthPrefixed;
constexpr std::size_t maxPending = 8;
constexpr auto clientLifetime = 5s;

bool fail(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

bool prepareDirectory(const Path& file, std::string* error) {
    if (file.filename().empty() || file.native().find(Path::value_type{}) != Path::string_type::npos)
        return fail(error, "Invalid instance lock path");
    std::error_code ec;
    const auto parent = file.parent_path();
    if (!parent.empty() && std::filesystem::create_directories(parent, ec))
        std::filesystem::permissions(parent, std::filesystem::perms::owner_all, ec);
    if (ec) return fail(error, ec.message());
    const auto status = std::filesystem::symlink_status(file, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) return fail(error, ec.message());
    if (std::filesystem::exists(status) && !std::filesystem::is_regular_file(status))
        return fail(error, "Instance lock must be a regular file");
    return true;
}

bool resolveEndpoint(const Path& file, Path& endpoint, std::string* error) {
#ifdef _WIN32
    // LocalServer maps the canonical name to a private, owner-only named pipe.
    std::error_code ec;
    endpoint = std::filesystem::canonical(file, ec);
    if (ec) return fail(error, ec.message());
    endpoint += ".activate";
#else
    // Identify the file, not its spelling. This also handles hard links and
    // avoids the Unix socket path limit, even for deeply nested profiles.
    struct stat info{};
    if (::lstat(file.c_str(), &info) != 0)
        return fail(error, std::generic_category().message(errno));
    if (!S_ISREG(info.st_mode) || info.st_uid != ::geteuid())
        return fail(error, "Instance lock must be a regular file owned by this user");
    const auto directory = "nuski-instance-" + std::to_string(info.st_uid) + "-"
                         + std::to_string(info.st_dev) + "-" + std::to_string(info.st_ino);
    // LocalServer requires a private 0700 directory and verifies peer credentials.
    endpoint = Path("/tmp") / directory / "activate";
#endif
    return true;
}

int remaining(Clock::time_point until) {
    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now());
    return static_cast<int>(std::max(0ms, ms).count());
}

template<class F>
bool retryUntil(Clock::time_point until, F attempt) {
    for (;;) {
        if (attempt()) return true;
        const auto now = Clock::now();
        if (now >= until) return false;
        std::this_thread::sleep_until(std::min(until, now + 20ms));
    }
}

struct Pending {
    LocalSocket peer;
    Clock::time_point expires;
};

} // namespace

struct SingleInstance::State {
    explicit State(const Path& file) : lock(file) {}

    ~State() { stopAccepting(); }

    void stopAccepting() noexcept {
        if (!server.isListening()) return;
        pending.clear();
        server.close();
#ifndef _WIN32
        // Only remove our now-empty socket directory. Never unlink a lock file.
        ::rmdir(directory.c_str());
#endif
    }

    bool start(const Path& file, InstanceMode mode, int timeoutMs, std::string* error) {
        if (mode == InstanceMode::Exclusive) return lock.tryLock(error);
        const auto until = Clock::now() + std::chrono::milliseconds(timeoutMs);
        // If the previous owner is shutting down, its lock may be released
        // during a retry. Only retry before sending any application data.
        if (!retryUntil(until, [&] {
            if (lock.tryLock(error)) return true;
            return resolveEndpoint(file, endpoint, error) &&
                   client.connect(endpoint, framing, remaining(until), error);
        })) return false;
        if (!lock.isLocked()) return true;
        if (!resolveEndpoint(file, endpoint, error)) return false;
        directory = endpoint.parent_path();
        return server.listen(endpoint, framing, error);
    }

    void acceptReady() {
        while (pending.size() < maxPending) {
            auto peer = server.accept(0);
            if (!peer) return;
            pending.push_back({std::move(*peer), Clock::now() + clientLifetime});
        }
    }

    std::optional<InstanceRequest> next() {
        acceptReady();
        for (auto it = pending.begin(); it != pending.end();) {
            auto frame = it->peer.receiveResult(0);
            if (frame.status == ReceiveStatus::Ok) {
                InstanceRequest request{std::move(frame.payload), std::move(it->peer)};
                pending.erase(it);
                return request;
            }
            if (frame.status == ReceiveStatus::Timeout && Clock::now() < it->expires)
                ++it;
            else
                it = pending.erase(it);
        }
        return std::nullopt;
    }

    FileLock lock;
    Path endpoint;
    Path directory;
    LocalServer server;
    LocalSocket client;
    std::deque<Pending> pending;
};

SingleInstance::SingleInstance() = default;
SingleInstance::~SingleInstance() = default;

InstanceRole SingleInstance::claim(const Path& file, InstanceMode mode, int timeoutMs,
                                   std::string* error) {
    if (error) error->clear();
    if (state_ || timeoutMs < 0) {
        fail(error, state_ ? "Instance already claimed" : "Invalid instance timeout");
        return InstanceRole::Unavailable;
    }
    if (!prepareDirectory(file, error)) return InstanceRole::Unavailable;
    auto state = std::make_unique<State>(file);
    if (!state->start(file, mode, timeoutMs, error)) return InstanceRole::Unavailable;
    state_ = std::move(state);
    return isPrimary() ? InstanceRole::Primary : InstanceRole::Secondary;
}

bool SingleInstance::isPrimary() const noexcept {
    return state_ && state_->lock.isLocked();
}

Path SingleInstance::endpoint() const {
    return state_ ? state_->endpoint : Path{};
}

bool SingleInstance::forward(std::string_view payload, std::string& reply, int timeoutMs,
                             std::string* error) {
    if (error) error->clear();
    if (!state_ || isPrimary()) return fail(error, "A secondary instance is required");
    if (timeoutMs < 0) return fail(error, "Invalid instance timeout");
    const auto until = Clock::now() + std::chrono::milliseconds(timeoutMs);
    LocalSocket peer = std::move(state_->client);
    if (!peer.isOpen() && !retryUntil(until, [&] {
        return peer.connect(state_->endpoint, framing, remaining(until), error);
    })) return false;
    if (!peer.send(payload, remaining(until), error)) return false;
    auto response = peer.receive(remaining(until), error);
    if (!response) return false;
    reply = std::move(*response);
    return true;
}

std::optional<InstanceRequest> SingleInstance::poll() {
    if (!state_ || !state_->server.isListening()) return std::nullopt;
    return state_->next();
}

void SingleInstance::stopAccepting() noexcept {
    if (state_) state_->stopAccepting();
}

void SingleInstance::close() noexcept {
    state_.reset();
}

} // namespace nuski::core
