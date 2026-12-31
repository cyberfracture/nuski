// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstdint>
#include <utility>

namespace nuski::window {
class Window;

namespace detail {
class WinFrameQueue;

// One borrowed handle, observed only on the window thread. A successful
// semaphore wait is a permit already acquired, even if a resize overtakes it.
class WinFrameWait {
public:
    enum class Result { Idle, Signaled, Timeout, Failed };

    WinFrameWait() = default;
    ~WinFrameWait() { cancel(); }
    WinFrameWait(const WinFrameWait&) = delete;
    WinFrameWait& operator=(const WinFrameWait&) = delete;

    bool arm(Window& window, void* handle, std::uint32_t timeoutMs);
    bool pending() const noexcept { return queue_ != nullptr; }
    Result take() noexcept { return std::exchange(result_, Result::Idle); }
    void cancel() noexcept;

private:
    friend class WinFrameQueue;
    WinFrameQueue* queue_{};
    Result result_{};
};
} // namespace detail
} // namespace nuski::window
